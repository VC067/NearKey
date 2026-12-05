#include <windows.h>
#include <initguid.h>
#include <credentialprovider.h>
#include <ntsecapi.h>
#include <process.h>
#include <ShlGuid.h>
#include <wincred.h>
#include <wtsapi32.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <cwchar>
#include <new>
#include <string_view>

#include "../common/handles.h"
#include "../common/ipc.h"

namespace {

constexpr CLSID kProviderId{0xbeaa18d8, 0x24e4, 0x46b1,
                            {0xae, 0x3b, 0xf3, 0x32, 0x7f, 0x29, 0xc8, 0x25}};
constexpr DWORD kProbeIntervalMs = 200;
constexpr DWORD kProbeTimeoutMs = 120;
constexpr UINT kProbeChanged = WM_APP + 1;
constexpr wchar_t kWindowClass[] = L"NearKey.Provider.Monitor";
constexpr size_t kSidCapacity = sizeof(nearkey::Request::sid) / sizeof(wchar_t);
constexpr wchar_t kSignInFailed[] = L"Use your Windows PIN or password to sign in.";

using nearkey::Code;
using nearkey::GrantSource;
using Clock = std::chrono::steady_clock;

enum Field : DWORD { Logo, Label, Status, Send, Submit, FieldCount };

struct FieldInfo {
    CREDENTIAL_PROVIDER_FIELD_TYPE type;
    const wchar_t* text;
    GUID purpose;
};

const FieldInfo kFields[]{
    {CPFT_TILE_IMAGE, L"Use phone fingerprint", CPFG_CREDENTIAL_PROVIDER_LOGO},
    {CPFT_SMALL_TEXT, L"Use phone fingerprint", CPFG_CREDENTIAL_PROVIDER_LABEL},
    {CPFT_LARGE_TEXT, L"Phone approval status", GUID{}},
    {CPFT_COMMAND_LINK, L"Send request to phone", GUID{}},
    {CPFT_SUBMIT_BUTTON, L"Unlock", GUID{}},
};

struct PhoneStatus {
    Code code{};
    GrantSource source{};
    bool operator==(const PhoneStatus&) const noexcept = default;
};

struct ProbeState {
    PhoneStatus phone;
    wchar_t sid[kSidCapacity]{};
    Clock::time_point sampled_at{};
};

bool IsEligible(PhoneStatus status) noexcept {
    switch (status.code) {
        case Code::ReadyForRequest:
        case Code::WaitingForPhone:
        case Code::Approving:
        case Code::PhoneNotSeen:
            return status.source == GrantSource::None;
        case Code::Ok:
            return status.source == GrantSource::Phone || status.source == GrantSource::Desktop;
        default:
            return false;
    }
}

HMODULE module_handle = nullptr;
std::atomic<long> object_count{0};
SRWLOCK window_class_lock = SRWLOCK_INIT;
unsigned window_class_users = 0;

struct ModuleReference {
    ModuleReference() noexcept { ++object_count; }
    ~ModuleReference() { --object_count; }
};

HRESULT CopyText(std::wstring_view value, PWSTR* output) noexcept {
    if (!output) return E_POINTER;
    *output = nullptr;
    const size_t bytes = value.size() * sizeof(wchar_t);
    auto* copy = static_cast<PWSTR>(CoTaskMemAlloc(bytes + sizeof(wchar_t)));
    if (!copy) return E_OUTOFMEMORY;
    memcpy(copy, value.data(), bytes);
    copy[value.size()] = L'\0';
    *output = copy;
    return S_OK;
}

template <size_t N>
std::wstring_view BoundedText(const wchar_t (&value)[N]) noexcept {
    const size_t length = wcsnlen_s(value, N);
    return length < N ? std::wstring_view{value, length} : std::wstring_view{};
}

bool IsLogonUiHost() noexcept {
    wchar_t image[MAX_PATH]{};
    wchar_t system[MAX_PATH]{};
    constexpr wchar_t suffix[] = L"\\LogonUI.exe";
    const DWORD image_length = GetModuleFileNameW(nullptr, image, ARRAYSIZE(image));
    const UINT system_length = GetSystemDirectoryW(system, ARRAYSIZE(system));
    if (image_length == 0 || image_length >= ARRAYSIZE(image) || system_length == 0 ||
        system_length + ARRAYSIZE(suffix) > ARRAYSIZE(system)) {
        return false;
    }
    memcpy(system + system_length, suffix, sizeof(suffix));
    if (_wcsicmp(image, system) != 0) return false;

    HANDLE raw_token{};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw_token)) return false;
    const auto token = nearkey::TakeHandle(raw_token);
    return nearkey::IsSystemToken(token.get());
}

bool ConsoleSession(DWORD& session) noexcept {
    return ProcessIdToSessionId(GetCurrentProcessId(), &session) && session != 0 &&
           session == WTSGetActiveConsoleSessionId() && !GetSystemMetrics(SM_REMOTESESSION);
}

bool IsLockedLocalSession(DWORD expected_session, PCWSTR account = nullptr,
                          PCWSTR computer = nullptr) noexcept {
    DWORD actual_session{};
    if (!ConsoleSession(actual_session) || actual_session != expected_session) return false;

    LPWSTR data = nullptr;
    DWORD bytes{};
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, actual_session, WTSSessionInfoEx,
                                     &data, &bytes)) {
        return false;
    }
    const auto* info = reinterpret_cast<const WTSINFOEXW*>(data);
    bool locked = false;
    if (info && bytes >= sizeof(WTSINFOEXW) && info->Level == 1) {
        const auto& session = info->Data.WTSInfoExLevel1;
        locked = session.SessionId == actual_session && session.SessionState == WTSActive &&
                 session.SessionFlags == WTS_SESSIONSTATE_LOCK && session.UserName[0] != L'\0' &&
                 session.LogonTime.QuadPart != 0 &&
                 (!account || _wcsicmp(account, session.UserName) == 0) &&
                 (!computer || _wcsicmp(computer, session.DomainName) == 0);
    }
    WTSFreeMemory(data);
    return locked;
}

HRESULT GetNegotiatePackage(ULONG& package) noexcept {
    HANDLE lsa{};
    NTSTATUS status = LsaConnectUntrusted(&lsa);
    if (status != 0) return HRESULT_FROM_WIN32(LsaNtStatusToWinError(status));
    char name[] = "Negotiate";
    LSA_STRING package_name{sizeof(name) - 1, sizeof(name), name};
    status = LsaLookupAuthenticationPackage(lsa, &package_name, &package);
    LsaDeregisterLogonProcess(lsa);
    return status == 0 ? S_OK : HRESULT_FROM_WIN32(LsaNtStatusToWinError(status));
}

HRESULT PackPassword(CREDENTIAL_PROVIDER_USAGE_SCENARIO scenario, std::wstring_view domain,
                     std::wstring_view account, wchar_t* password, DWORD password_chars,
                     CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION& output) noexcept {
    ULONG package{};
    const HRESULT hr = GetNegotiatePackage(package);
    if (FAILED(hr)) return hr;

    std::array<wchar_t, 2048> protected_password{};
    nearkey::WipeOnExit wipe{protected_password};
    DWORD protected_chars = static_cast<DWORD>(protected_password.size());
    if (!CredProtectW(FALSE, password, password_chars, protected_password.data(), &protected_chars,
                      nullptr)) {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    const size_t protected_length = wcsnlen_s(protected_password.data(), protected_password.size());
    if (protected_length == 0 || protected_length >= protected_password.size()) return E_FAIL;

    const std::wstring_view secret{protected_password.data(), protected_length};
    const size_t total_bytes = sizeof(KERB_INTERACTIVE_UNLOCK_LOGON) +
                               (domain.size() + account.size() + secret.size()) * sizeof(wchar_t);
    auto* raw = static_cast<BYTE*>(CoTaskMemAlloc(total_bytes));
    if (!raw) return E_OUTOFMEMORY;

    auto* credential = ::new (raw) KERB_INTERACTIVE_UNLOCK_LOGON{};
    credential->Logon.MessageType =
        scenario == CPUS_UNLOCK_WORKSTATION ? KerbWorkstationUnlockLogon : KerbInteractiveLogon;
    size_t offset = sizeof(*credential);
    const auto append = [raw, &offset](UNICODE_STRING& field, std::wstring_view value) {
        const size_t bytes = value.size() * sizeof(wchar_t);
        field.Length = static_cast<USHORT>(bytes);
        field.MaximumLength = field.Length;
        // Negotiate expects offsets from the start of this self-contained buffer.
        field.Buffer = reinterpret_cast<PWSTR>(offset);
        memcpy(raw + offset, value.data(), bytes);
        offset += bytes;
    };
    append(credential->Logon.LogonDomainName, domain);
    append(credential->Logon.UserName, account);
    append(credential->Logon.Password, secret);

    output.ulAuthenticationPackage = package;
    output.clsidCredentialProvider = kProviderId;
    output.cbSerialization = static_cast<ULONG>(total_bytes);
    output.rgbSerialization = raw;
    return S_OK;
}

HRESULT CreateTileImage(HBITMAP* output) noexcept {
    if (!output) return E_POINTER;
    *output = nullptr;
    constexpr int size = 72;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = size;
    info.bmiHeader.biHeight = -size;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* image{};
    HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &image, nullptr, 0);
    if (!bitmap) return E_OUTOFMEMORY;

    auto* pixels = static_cast<DWORD*>(image);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const int d = (x - 36) * (x - 36) + (y - 30) * (y - 30);
            const bool shackle =
                (y <= 30 && d <= 14 * 14 && d >= 9 * 9) ||
                (y > 30 && y < 36 && ((x >= 22 && x <= 27) || (x >= 45 && x <= 50)));
            const bool body = x >= 18 && x <= 54 && y >= 35 && y <= 55;
            const bool keyhole = x >= 34 && x <= 38 && y >= 41 && y <= 49;
            pixels[y * size + x] = (shackle || (body && !keyhole)) ? 0xffeaf1ff : 0xff223047;
        }
    }
    *output = bitmap;
    return S_OK;
}

class Credential final : public ICredentialProviderCredential2 {
public:
    Credential(CREDENTIAL_PROVIDER_USAGE_SCENARIO scenario, DWORD session, PCWSTR sid,
               PhoneStatus phone) noexcept
        : scenario_(scenario), session_(session), phone_(phone) {
        wcscpy_s(sid_, sid);
    }

    ~Credential() { UnAdvise(); }

    IFACEMETHODIMP QueryInterface(REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (iid != __uuidof(IUnknown) && iid != __uuidof(ICredentialProviderCredential) &&
            iid != __uuidof(ICredentialProviderCredential2)) {
            return E_NOINTERFACE;
        }
        *object = static_cast<ICredentialProviderCredential2*>(this);
        AddRef();
        return S_OK;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override { return ++references_; }
    IFACEMETHODIMP_(ULONG) Release() override {
        const ULONG count = --references_;
        if (!count) delete this;
        return count;
    }

    IFACEMETHODIMP Advise(ICredentialProviderCredentialEvents* events) override {
        if (events) events->AddRef();
        UnAdvise();
        events_ = events;
        return S_OK;
    }
    IFACEMETHODIMP UnAdvise() override {
        if (events_) {
            auto* events = events_;
            events_ = nullptr;
            events->Release();
        }
        return S_OK;
    }
    IFACEMETHODIMP SetSelected(BOOL* auto_submit) override {
        if (!auto_submit) return E_POINTER;
        *auto_submit = FALSE;
        return S_OK;
    }
    IFACEMETHODIMP SetDeselected() override {
        // Re-enumeration for a fresh grant can deselect the tile. Preserve
        // that grant, but abandon intent if the user leaves while waiting.
        if (phone_.source != GrantSource::Desktop) desktop_requested_ = false;
        return S_OK;
    }

    bool CanSubmit(PhoneStatus phone) const noexcept {
        return !attempted_ && phone == phone_ && phone.code == Code::Ok &&
            (phone.source == GrantSource::Phone ||
             (phone.source == GrantSource::Desktop && desktop_requested_));
    }

    bool CanUseObservation(Clock::time_point sampled_at) const noexcept {
        return sampled_at >= request_accepted_at_;
    }

    void UpdateStatus(PhoneStatus phone) noexcept {
        if (phone == phone_) return;
        phone_ = phone;
        if (phone.code == Code::ReadyForRequest || phone.code == Code::PhoneNotSeen) {
            desktop_requested_ = false;
        }
        if (!attempted_) feedback_ = nullptr;
        UpdateFields();
    }

    IFACEMETHODIMP GetFieldState(DWORD field, CREDENTIAL_PROVIDER_FIELD_STATE* state,
                                CREDENTIAL_PROVIDER_FIELD_INTERACTIVE_STATE* interactive) override {
        if (!state || !interactive) return E_POINTER;
        if (field >= FieldCount) return E_INVALIDARG;
        *state = FieldState(field);
        *interactive = CPFIS_NONE;
        return S_OK;
    }

    IFACEMETHODIMP GetStringValue(DWORD field, PWSTR* text) override {
        if (field == Status) return CopyText(StatusText(), text);
        if (field == Label || field == Send || field == Submit) {
            return CopyText(kFields[field].text, text);
        }
        return E_INVALIDARG;
    }

    IFACEMETHODIMP GetBitmapValue(DWORD field, HBITMAP* bitmap) override {
        if (field != Logo) return E_INVALIDARG;
        return CreateTileImage(bitmap);
    }

    IFACEMETHODIMP GetCheckboxValue(DWORD, BOOL*, PWSTR*) override { return E_NOTIMPL; }
    IFACEMETHODIMP GetSubmitButtonValue(DWORD field, DWORD* adjacent) override {
        if (!adjacent) return E_POINTER;
        if (field != Submit) return E_INVALIDARG;
        *adjacent = Status;
        return S_OK;
    }
    IFACEMETHODIMP GetComboBoxValueCount(DWORD, DWORD*, DWORD*) override { return E_NOTIMPL; }
    IFACEMETHODIMP GetComboBoxValueAt(DWORD, DWORD, PWSTR*) override { return E_NOTIMPL; }
    IFACEMETHODIMP SetStringValue(DWORD, PCWSTR) override { return E_NOTIMPL; }
    IFACEMETHODIMP SetCheckboxValue(DWORD, BOOL) override { return E_NOTIMPL; }
    IFACEMETHODIMP SetComboBoxSelectedValue(DWORD, DWORD) override { return E_NOTIMPL; }
    IFACEMETHODIMP CommandLinkClicked(DWORD field) override {
        if (field != Send) return E_INVALIDARG;
        if (!CanRequest() || !IsLockedLocalSession(session_)) return S_OK;

        nearkey::Request request{};
        request.command = nearkey::Command::RequestPhone;
        request.session_id = session_;
        wcscpy_s(request.sid, sid_);
        nearkey::Response response{};
        nearkey::WipeOnExit wipe{response};
        if (!nearkey::CallPipe(nearkey::kProviderPipe, request, response, kProbeTimeoutMs) ||
            BoundedText(response.sid) != sid_) {
            ShowFeedback(L"Could not send the request. Try again.");
            return S_OK;
        }

        if (response.code == Code::WaitingForPhone || response.code == Code::Approving) {
            request_accepted_at_ = Clock::now();
            desktop_requested_ = true;
            UpdateStatus({response.code, GrantSource::None});
        } else if (response.code == Code::PhoneNotSeen) {
            UpdateStatus({response.code, GrantSource::None});
        }
        return S_OK;
    }

    IFACEMETHODIMP GetSerialization(CREDENTIAL_PROVIDER_GET_SERIALIZATION_RESPONSE* result,
                                    CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION* output,
                                    PWSTR* status, CREDENTIAL_PROVIDER_STATUS_ICON* icon) override {
        if (!result || !output || !status || !icon) return E_POINTER;
        *result = CPGSR_NO_CREDENTIAL_NOT_FINISHED;
        *output = {};
        *status = nullptr;
        *icon = CPSI_NONE;
        if (!CanSubmit(phone_) || !IsLockedLocalSession(session_)) return S_OK;

        nearkey::Request request{};
        request.command = nearkey::Command::Consume;
        request.session_id = session_;
        request.grant_source = phone_.source;
        wcscpy_s(request.sid, sid_);
        nearkey::Response response{};
        nearkey::WipeOnExit wipe{response};
        if (!nearkey::CallPipe(nearkey::kProviderPipe, request, response, kProbeTimeoutMs) ||
            response.code != Code::Ok || response.grant_source != request.grant_source) {
            UpdateStatus({Code::PhoneNotSeen, GrantSource::None});
            ShowFeedback(L"Phone approval expired. Send another request.");
            return S_OK;
        }
        attempted_ = true;
        const auto account = BoundedText(response.account);
        const auto password = BoundedText(response.password);
        if (BoundedText(response.sid) != sid_ || account.empty() || password.empty()) {
            ShowFeedback(kSignInFailed);
            return S_OK;
        }

        wchar_t computer[MAX_COMPUTERNAME_LENGTH + 1]{};
        DWORD computer_chars = ARRAYSIZE(computer);
        if (!GetComputerNameW(computer, &computer_chars) ||
            !IsLockedLocalSession(session_, response.account, computer)) {
            ShowFeedback(kSignInFailed);
            return S_OK;
        }

        const HRESULT hr = PackPassword(scenario_, {computer, computer_chars}, account,
                                        response.password, static_cast<DWORD>(password.size() + 1),
                                        *output);
        if (SUCCEEDED(hr)) {
            *result = CPGSR_RETURN_CREDENTIAL_FINISHED;
        } else {
            ShowFeedback(kSignInFailed);
        }
        return S_OK;
    }

    IFACEMETHODIMP ReportResult(NTSTATUS status, NTSTATUS, PWSTR* text,
                                CREDENTIAL_PROVIDER_STATUS_ICON* icon) override {
        if (!text || !icon) return E_POINTER;
        *text = nullptr;
        *icon = CPSI_NONE;
        if (status == 0) return S_OK;
        *icon = CPSI_ERROR;
        ShowFeedback(kSignInFailed);
        return CopyText(kSignInFailed, text);
    }

    IFACEMETHODIMP GetUserSid(PWSTR* sid) override { return CopyText(sid_, sid); }

private:
    bool CanRequest() const noexcept {
        return !attempted_ && (phone_.code == Code::ReadyForRequest || phone_.code == Code::PhoneNotSeen);
    }

    CREDENTIAL_PROVIDER_FIELD_STATE FieldState(DWORD field) const noexcept {
        if (field == Logo || field == Label) return CPFS_DISPLAY_IN_BOTH;
        if ((field == Send && !CanRequest()) || (field == Submit && !CanSubmit(phone_))) {
            return CPFS_HIDDEN;
        }
        return CPFS_DISPLAY_IN_SELECTED_TILE;
    }

    PCWSTR StatusText() const noexcept {
        if (feedback_) return feedback_;
        if (attempted_) return kSignInFailed;
        switch (phone_.code) {
            case Code::ReadyForRequest: return L"Approve sign-in on your paired Android phone.";
            case Code::WaitingForPhone: return L"Looking for your phone...";
            case Code::Approving: return L"Approve the NearKey request on your phone.";
            case Code::PhoneNotSeen: return L"No approval received. Send another request.";
            case Code::Ok:
                return CanSubmit(phone_) ? L"Phone approved." : L"Request ended. Try again shortly.";
            default: return kSignInFailed;
        }
    }

    void ShowFeedback(PCWSTR text) noexcept {
        feedback_ = text;
        UpdateFields();
    }

    void UpdateFields() noexcept {
        if (!events_) return;
        auto* events = events_;
        events->AddRef();
        ICredentialProviderCredentialEvents2* batch = nullptr;
        events->QueryInterface(IID_PPV_ARGS(&batch));
        const bool batching = batch && SUCCEEDED(batch->BeginFieldUpdates());
        events->SetFieldString(this, Status, StatusText());
        events->SetFieldState(this, Send, FieldState(Send));
        events->SetFieldState(this, Submit, FieldState(Submit));
        if (batching) batch->EndFieldUpdates();
        if (batch) batch->Release();
        events->Release();
    }

    ModuleReference module_;
    std::atomic<ULONG> references_{1};
    CREDENTIAL_PROVIDER_USAGE_SCENARIO scenario_;
    DWORD session_;
    wchar_t sid_[kSidCapacity]{};
    PhoneStatus phone_;
    ICredentialProviderCredentialEvents* events_ = nullptr;
    PCWSTR feedback_ = nullptr;
    Clock::time_point request_accepted_at_{};
    bool desktop_requested_ = false;
    bool attempted_ = false;
};

class Provider final : public ICredentialProvider, public ICredentialProviderSetUserArray {
public:
    ~Provider() {
        UnAdvise();
        if (users_) users_->Release();
    }

    IFACEMETHODIMP QueryInterface(REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(ICredentialProvider)) {
            *object = static_cast<ICredentialProvider*>(this);
        } else if (iid == __uuidof(ICredentialProviderSetUserArray)) {
            *object = static_cast<ICredentialProviderSetUserArray*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override { return ++references_; }
    IFACEMETHODIMP_(ULONG) Release() override {
        const ULONG count = --references_;
        if (!count) delete this;
        return count;
    }

    IFACEMETHODIMP SetUsageScenario(CREDENTIAL_PROVIDER_USAGE_SCENARIO scenario, DWORD) override {
        scenario_ = CPUS_INVALID;
        if (scenario != CPUS_LOGON && scenario != CPUS_UNLOCK_WORKSTATION) return E_NOTIMPL;
        scenario_ = scenario;
        return S_OK;
    }

    IFACEMETHODIMP SetSerialization(const CREDENTIAL_PROVIDER_CREDENTIAL_SERIALIZATION*) override {
        return E_NOTIMPL;
    }

    IFACEMETHODIMP Advise(ICredentialProviderEvents* events, UINT_PTR context) override {
        UnAdvise();
        if (!events || scenario_ == CPUS_INVALID || !IsLogonUiHost() || !ConsoleSession(session_)) {
            return S_OK;
        }
        events_ = events;
        events_->AddRef();
        context_ = context;
        if (!StartMonitor()) UnAdvise();
        return S_OK;
    }

    IFACEMETHODIMP UnAdvise() override {
        StopMonitor();
        ClearTile();
        notified_ = {};
        if (events_) {
            auto* events = events_;
            events_ = nullptr;
            events->Release();
        }
        return S_OK;
    }

    IFACEMETHODIMP GetFieldDescriptorCount(DWORD* count) override {
        if (!count) return E_POINTER;
        *count = FieldCount;
        return S_OK;
    }

    IFACEMETHODIMP GetFieldDescriptorAt(DWORD i, CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR** field) override {
        if (!field) return E_POINTER;
        *field = nullptr;
        if (i >= FieldCount) return E_INVALIDARG;
        auto* descriptor = static_cast<CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR*>(
            CoTaskMemAlloc(sizeof(CREDENTIAL_PROVIDER_FIELD_DESCRIPTOR)));
        if (!descriptor) return E_OUTOFMEMORY;
        *descriptor = {i, kFields[i].type, nullptr, kFields[i].purpose};
        const HRESULT hr = CopyText(kFields[i].text, &descriptor->pszLabel);
        if (FAILED(hr)) {
            CoTaskMemFree(descriptor);
            return hr;
        }
        *field = descriptor;
        return S_OK;
    }

    IFACEMETHODIMP GetCredentialCount(DWORD* count, DWORD* default_index, BOOL* auto_submit) override {
        if (!count || !default_index || !auto_submit) return E_POINTER;
        *count = 0;
        *default_index = CREDENTIAL_PROVIDER_NO_DEFAULT;
        *auto_submit = FALSE;
        const auto state = ReadProbe();
        if (!state.sid[0] || !IsLockedLocalSession(session_) || !ContainsUser(state.sid)) {
            ClearTile();
            return S_OK;
        }
        if (wcscmp(state.sid, tile_sid_) != 0) ClearTile();
        if (!tile_) {
            tile_ = new (std::nothrow) Credential(scenario_, session_, state.sid, state.phone);
            if (!tile_) return S_OK;
            wcscpy_s(tile_sid_, state.sid);
        }
        *count = 1;
        if (tile_->CanSubmit(state.phone)) {
            *default_index = 0;
            *auto_submit = TRUE;
        }
        return S_OK;
    }

    IFACEMETHODIMP GetCredentialAt(DWORD i, ICredentialProviderCredential** credential) override {
        if (!credential) return E_POINTER;
        *credential = nullptr;
        if (i != 0 || !tile_) return E_INVALIDARG;
        tile_->AddRef();
        *credential = tile_;
        return S_OK;
    }

    IFACEMETHODIMP SetUserArray(ICredentialProviderUserArray* users) override {
        if (users) users->AddRef();
        if (users_) users_->Release();
        users_ = users;
        return S_OK;
    }

private:
    bool ContainsUser(PCWSTR sid) const noexcept {
        DWORD count{};
        if (!users_ || FAILED(users_->GetCount(&count))) return false;
        for (DWORD i = 0; i < count; ++i) {
            ICredentialProviderUser* user = nullptr;
            if (FAILED(users_->GetAt(i, &user)) || !user) continue;
            PWSTR user_sid = nullptr;
            const HRESULT hr = user->GetSid(&user_sid);
            user->Release();
            const bool match = SUCCEEDED(hr) && user_sid && wcscmp(user_sid, sid) == 0;
            CoTaskMemFree(user_sid);
            if (match) return true;
        }
        return false;
    }

    void ClearTile() noexcept {
        if (tile_) {
            tile_->Release();
            tile_ = nullptr;
        }
        tile_sid_[0] = L'\0';
    }

    bool StartMonitor() noexcept {
        stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!stop_) return false;
        AcquireSRWLockExclusive(&window_class_lock);
        if (window_class_users == 0) {
            WNDCLASSW wc{};
            wc.hInstance = module_handle;
            wc.lpfnWndProc = MonitorWindowProc;
            wc.lpszClassName = kWindowClass;
            has_window_class_ = RegisterClassW(&wc) != 0;
        } else {
            has_window_class_ = true;
        }
        if (has_window_class_) ++window_class_users;
        ReleaseSRWLockExclusive(&window_class_lock);
        if (!has_window_class_) return false;

        window_ = CreateWindowExW(0, kWindowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                  module_handle, this);
        if (!window_) return false;
        worker_ = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, MonitorThread, this, 0, nullptr));
        return worker_ != nullptr;
    }

    void StopMonitor() noexcept {
        if (stop_) SetEvent(stop_);
        if (worker_) {
            // The worker only waits on stop_ and a cancellable, bounded local IPC call.
            WaitForSingleObject(worker_, INFINITE);
            CloseHandle(worker_);
            worker_ = nullptr;
        }
        if (window_) {
            DestroyWindow(window_);
            window_ = nullptr;
        }
        if (stop_) {
            CloseHandle(stop_);
            stop_ = nullptr;
        }
        if (has_window_class_) {
            AcquireSRWLockExclusive(&window_class_lock);
            if (--window_class_users == 0) UnregisterClassW(kWindowClass, module_handle);
            ReleaseSRWLockExclusive(&window_class_lock);
            has_window_class_ = false;
        }
        probe_ = {};
        recheck_ = false;
    }

    ProbeState ReadProbe() noexcept {
        AcquireSRWLockShared(&probe_lock_);
        const auto state = probe_;
        ReleaseSRWLockShared(&probe_lock_);
        return state;
    }

    void Notify() noexcept {
        const auto state = ReadProbe();
        const bool user_changed = wcscmp(state.sid, notified_.sid) != 0;
        if (!events_) return;

        bool auto_submit = state.phone.code == Code::Ok && state.phone.source == GrantSource::Phone;
        const bool same_tile = tile_ && wcscmp(state.sid, tile_sid_) == 0;
        if (same_tile && !tile_->CanUseObservation(state.sampled_at)) {
            // An idle reply can be queued before CommandLinkClicked's accepted
            // response. Wait for a probe that started after the click's reply.
            recheck_ = true;
            return;
        }
        const bool new_status = user_changed || state.phone != notified_.phone;
        notified_ = state;

        if (same_tile) {
            auto* tile = tile_;
            tile->AddRef();
            tile->UpdateStatus(state.phone);
            auto_submit = tile == tile_ && tile->CanSubmit(state.phone);
            tile->Release();
        }
        if (!events_ || (!user_changed && !(new_status && auto_submit))) return;
        auto* events = events_;
        events->AddRef();
        events->CredentialsChanged(context_);
        events->Release();
    }

    static LRESULT CALLBACK MonitorWindowProc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        }
        if (message == kProbeChanged) {
            auto* self = reinterpret_cast<Provider*>(GetWindowLongPtrW(window, GWLP_USERDATA));
            if (self) {
                self->AddRef();
                self->Notify();
                self->Release();
            }
            return 0;
        }
        return DefWindowProcW(window, message, wp, lp);
    }

    static unsigned WINAPI MonitorThread(void* owner) noexcept {
        auto& self = *static_cast<Provider*>(owner);
        nearkey::Request request{};
        request.command = nearkey::Command::Probe;
        request.session_id = self.session_;
        unsigned failed_probes = 0;
        do {
            nearkey::Response response{};
            nearkey::WipeOnExit wipe{response};
            ProbeState state{};
            state.sampled_at = Clock::now();
            if (WTSGetActiveConsoleSessionId() == request.session_id) {
                if (nearkey::CallPipe(nearkey::kProviderPipe, request, response, kProbeTimeoutMs)) {
                    failed_probes = 0;
                    const PhoneStatus phone{response.code, response.grant_source};
                    if (IsEligible(phone) && !BoundedText(response.sid).empty()) {
                        state.phone = phone;
                        wcscpy_s(state.sid, response.sid);
                    }
                } else if (++failed_probes < 3) {
                    // The single pipe can be busy servicing this tile's click.
                    continue;
                }
            }
            AcquireSRWLockExclusive(&self.probe_lock_);
            const bool changed = state.phone != self.probe_.phone || wcscmp(state.sid, self.probe_.sid) != 0;
            self.probe_ = state;
            ReleaseSRWLockExclusive(&self.probe_lock_);
            const bool recheck = self.recheck_.exchange(false);
            if (changed || recheck) PostMessageW(self.window_, kProbeChanged, 0, 0);
        } while (WaitForSingleObject(self.stop_, kProbeIntervalMs) == WAIT_TIMEOUT);
        return 0;
    }

    ModuleReference module_;
    std::atomic<ULONG> references_{1};
    CREDENTIAL_PROVIDER_USAGE_SCENARIO scenario_ = CPUS_INVALID;
    ICredentialProviderEvents* events_ = nullptr;
    ICredentialProviderUserArray* users_ = nullptr;
    UINT_PTR context_ = 0;
    DWORD session_ = 0;
    Credential* tile_ = nullptr;
    wchar_t tile_sid_[kSidCapacity]{};
    ProbeState notified_{};

    HWND window_ = nullptr;
    bool has_window_class_ = false;
    HANDLE stop_ = nullptr;
    HANDLE worker_ = nullptr;
    SRWLOCK probe_lock_ = SRWLOCK_INIT;
    ProbeState probe_{};
    std::atomic<bool> recheck_{false};
};

class Factory final : public IClassFactory {
public:
    IFACEMETHODIMP QueryInterface(REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (iid != __uuidof(IUnknown) && iid != __uuidof(IClassFactory)) return E_NOINTERFACE;
        *object = static_cast<IClassFactory*>(this);
        AddRef();
        return S_OK;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override { return ++references_; }
    IFACEMETHODIMP_(ULONG) Release() override {
        const ULONG count = --references_;
        if (!count) delete this;
        return count;
    }

    IFACEMETHODIMP CreateInstance(IUnknown* outer, REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        auto* provider = new (std::nothrow) Provider();
        if (!provider) return E_OUTOFMEMORY;
        const HRESULT hr = provider->QueryInterface(iid, object);
        provider->Release();
        return hr;
    }

    IFACEMETHODIMP LockServer(BOOL lock) override {
        if (lock) {
            ++object_count;
        } else {
            --object_count;
        }
        return S_OK;
    }

private:
    ModuleReference module_;
    std::atomic<ULONG> references_{1};
};

} // namespace

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) module_handle = module;
    return TRUE;
}

STDAPI DllCanUnloadNow() {
    return object_count.load() == 0 ? S_OK : S_FALSE;
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void** object) {
    if (!object) return E_POINTER;
    *object = nullptr;
    if (clsid != kProviderId) return CLASS_E_CLASSNOTAVAILABLE;
    auto* factory = new (std::nothrow) Factory();
    if (!factory) return E_OUTOFMEMORY;
    const HRESULT hr = factory->QueryInterface(iid, object);
    factory->Release();
    return hr;
}
