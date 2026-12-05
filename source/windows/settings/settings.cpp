#include <windows.h>
#include <wtsapi32.h>

#include <array>
#include <cstdlib>
#include <cwchar>
#include <iterator>

#include "../common/ipc.h"
#include "resource.h"

namespace {

constexpr DWORD kSettingsTimeoutMs = 3000;
constexpr int kMinThreshold = -85;
constexpr int kMaxThreshold = -35;
constexpr int kPhoneKeyLength = 128;
constexpr UINT_PTR kConnectionTimer = 1;

struct SettingsState {
    DWORD session_id{};
    wchar_t account[std::size(nearkey::Request{}.account)]{};
    std::array<wchar_t, kPhoneKeyLength + 1> phone_key{};
    bool enrolled{};
    ULONGLONG test_until{};
    bool high_contrast{};
    HFONT title_font{};
    HFONT section_font{};

    ~SettingsState() {
        if (title_font) DeleteObject(title_font);
        if (section_font) DeleteObject(section_font);
    }
};

template<size_t N>
bool ReadSessionText(DWORD session, WTS_INFO_CLASS field, wchar_t (&text)[N]) {
    LPWSTR raw{};
    DWORD bytes{};
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, session, field, &raw, &bytes))
        return false;
    const size_t capacity = bytes / sizeof(wchar_t);
    const size_t length = raw ? wcsnlen_s(raw, capacity) : 0;
    const bool copied = length > 0 && length < N &&
        wcsncpy_s(text, raw, length) == 0;
    WTSFreeMemory(raw);
    return copied;
}

bool GetConsoleAccount(SettingsState& state) {
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &state.session_id) ||
        state.session_id == 0 || state.session_id != WTSGetActiveConsoleSessionId()) {
        return false;
    }
    wchar_t computer[MAX_COMPUTERNAME_LENGTH + 1]{};
    DWORD length = static_cast<DWORD>(std::size(computer));
    if (!GetComputerNameW(computer, &length)) return false;

    wchar_t domain[MAX_COMPUTERNAME_LENGTH + 1]{};
    return ReadSessionText(state.session_id, WTSDomainName, domain) &&
        CompareStringOrdinal(domain, -1, computer, -1, TRUE) == CSTR_EQUAL &&
        ReadSessionText(state.session_id, WTSUserName, state.account);
}

void SetStatus(HWND dialog, const wchar_t* text) {
    SetDlgItemTextW(dialog, IDC_STATUS, text);
}

void ShowAccount(HWND dialog, const SettingsState& state, const wchar_t* status) {
    wchar_t line[std::size(nearkey::Request{}.account) + 16]{};
    wcscpy_s(line, status);
    wcscat_s(line, L"  \u00b7  ");
    wcscat_s(line, state.account);
    SetDlgItemTextW(dialog, IDC_ACCOUNT, line);
}

void UpdateFonts(HWND dialog, SettingsState& state, UINT dpi) {
    LOGFONTW font{};
    font.lfWeight = FW_SEMIBOLD;
    wcscpy_s(font.lfFaceName, L"Segoe UI");

    font.lfHeight = -MulDiv(20, dpi, 72);
    if (const auto title = CreateFontIndirectW(&font)) {
        SendDlgItemMessageW(dialog, IDC_TITLE, WM_SETFONT, reinterpret_cast<WPARAM>(title), TRUE);
        if (state.title_font) DeleteObject(state.title_font);
        state.title_font = title;
    }
    font.lfHeight = -MulDiv(11, dpi, 72);
    if (const auto section = CreateFontIndirectW(&font)) {
        for (const int id : {IDC_PAIRING_TITLE, IDC_PROXIMITY_TITLE})
            SendDlgItemMessageW(dialog, id, WM_SETFONT, reinterpret_cast<WPARAM>(section), TRUE);
        if (state.section_font) DeleteObject(state.section_font);
        state.section_font = section;
    }
}

bool IsHighContrast() noexcept {
    HIGHCONTRASTW contrast{};
    contrast.cbSize = sizeof(contrast);
    return !SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) ||
        (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

INT_PTR ColorLabel(HDC dc, int id) noexcept {
    if (id == IDC_PHONE_KEY || id == IDC_PASSWORD || id == IDC_RSSI) return FALSE;
    COLORREF foreground = RGB(28, 36, 56);
    if (id == IDC_TITLE) foreground = RGB(61, 80, 189);
    if (id == IDC_ACCOUNT || id == IDC_PAIRING_HELP || id == IDC_SECURITY_NOTE ||
        id == IDC_RANGE_HELP) foreground = RGB(78, 90, 114);
    SetTextColor(dc, foreground);
    SetBkMode(dc, TRANSPARENT);
    return reinterpret_cast<INT_PTR>(GetStockObject(WHITE_BRUSH));
}

void ClearPassword(HWND dialog) {
    SetDlgItemTextW(dialog, IDC_PASSWORD, L"");
    SendDlgItemMessageW(dialog, IDC_PASSWORD, EM_EMPTYUNDOBUFFER, 0, 0);
}

void ShowEnrollment(HWND dialog, SettingsState& state, const nearkey::Response& response) {
    state.enrolled = response.code == nearkey::Code::Ok;
    state.phone_key.fill(L'\0');
    if (state.enrolled) {
        wcsncpy_s(state.phone_key.data(), state.phone_key.size(), response.public_key_hex,
                  kPhoneKeyLength);
    }
    SetDlgItemTextW(dialog, IDC_PHONE_KEY, state.phone_key.data());
    SetDlgItemInt(dialog, IDC_RSSI, static_cast<UINT>(response.near_dbm), TRUE);
    CheckDlgButton(dialog, IDC_AUTO_LOCK, response.autolock ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(dialog, IDC_CONSENT, state.enrolled ? BST_CHECKED : BST_UNCHECKED);
    SetDlgItemTextW(dialog, IDC_ENROLL, state.enrolled ? L"&Save changes" : L"&Connect phone");
    EnableWindow(GetDlgItem(dialog, IDC_DISABLE), state.enrolled);
    EnableWindow(GetDlgItem(dialog, IDC_TEST_CONNECTION), state.enrolled);
}

bool ReadPhoneKey(HWND dialog, nearkey::Request& request) {
    if (GetWindowTextLengthW(GetDlgItem(dialog, IDC_PHONE_KEY)) != kPhoneKeyLength ||
        GetDlgItemTextW(dialog, IDC_PHONE_KEY, request.public_key_hex,
                        static_cast<int>(std::size(request.public_key_hex))) != kPhoneKeyLength) {
        return false;
    }
    for (std::size_t index = 0; index < kPhoneKeyLength; ++index) {
        wchar_t& character = request.public_key_hex[index];
        if (character >= L'A' && character <= L'F') character += L'a' - L'A';
        const bool digit = character >= L'0' && character <= L'9';
        const bool letter = character >= L'a' && character <= L'f';
        if (!digit && !letter) return false;
    }
    return true;
}

bool ReadThreshold(HWND dialog, nearkey::Request& request) {
    wchar_t text[9]{};
    GetDlgItemTextW(dialog, IDC_RSSI, text, static_cast<int>(std::size(text)));
    wchar_t* end{};
    const long threshold = std::wcstol(text, &end, 10);
    if (end == text || *end || threshold < kMinThreshold || threshold > kMaxThreshold) {
        return false;
    }
    request.near_dbm = static_cast<int32_t>(threshold);
    return true;
}

void FinishConnectionCheck(HWND dialog, SettingsState& state) {
    KillTimer(dialog, kConnectionTimer);
    state.test_until = 0;
    EnableWindow(GetDlgItem(dialog, IDC_TEST_CONNECTION), state.enrolled);
}

void CheckConnection(HWND dialog, SettingsState& state, bool start) {
    nearkey::Request request{};
    request.session_id = state.session_id;
    request.command = start ? nearkey::Command::TestConnection : nearkey::Command::ConnectionStatus;
    nearkey::Response response{};
    if (!nearkey::CallPipe(nearkey::kSettingsPipe, request, response, start ? kSettingsTimeoutMs : 180)) {
        if (!start && GetTickCount64() < state.test_until) return;
        FinishConnectionCheck(dialog, state);
        SetStatus(dialog, L"The NearKey service could not be reached.");
        return;
    }

    using nearkey::Code;
    if (response.code == Code::WaitingForPhone || response.code == Code::Approving) {
        if (start) {
            if (!SetTimer(dialog, kConnectionTimer, 500, nullptr)) {
                SetStatus(dialog, L"Could not show the connection result. Try Test connection again.");
                return;
            }
            state.test_until = GetTickCount64() + 55'000;
            EnableWindow(GetDlgItem(dialog, IDC_TEST_CONNECTION), FALSE);
        }
        SetStatus(dialog, response.code == Code::WaitingForPhone
            ? L"On your phone, tap Unlock PC. Then approve with biometrics."
            : L"Phone found. Complete the biometric prompt on your phone.");
        return;
    }

    FinishConnectionCheck(dialog, state);
    switch (response.code) {
        case Code::Connected:
            ShowAccount(dialog, state, L"Phone verified");
            SetStatus(dialog, L"Connected. Lock Windows to try an unlock.");
            break;
        case Code::BluetoothUnavailable:
            SetStatus(dialog, L"Windows Bluetooth is unavailable. Turn it on and test again.");
            break;
        case Code::PhoneNotSeen:
            SetStatus(dialog, L"No nearby phone answered. Check Bluetooth pairing and retry beside the PC.");
            break;
        case Code::PhoneNotVerified:
            SetStatus(dialog, L"Phone approval failed. Check the phone key and try Test connection again.");
            break;
        default:
            SetStatus(dialog, L"Connection test ended. Keep Windows signed in and try again.");
            break;
    }
}

void EditEnrollment(HWND dialog, SettingsState& state) {
    nearkey::Request request{};
    request.command = nearkey::Command::SaveConfig;
    request.session_id = state.session_id;
    request.autolock = IsDlgButtonChecked(dialog, IDC_AUTO_LOCK) == BST_CHECKED;

    if (!ReadPhoneKey(dialog, request)) {
        SetStatus(dialog, L"Paste the 128-character phone key shown in NearKey on Android.");
        SetFocus(GetDlgItem(dialog, IDC_PHONE_KEY));
        return;
    }
    if (!ReadThreshold(dialog, request)) {
        SetStatus(dialog, L"Enter a signal threshold from -85 to -35 dBm.");
        SetFocus(GetDlgItem(dialog, IDC_RSSI));
        return;
    }
    if (IsDlgButtonChecked(dialog, IDC_CONSENT) != BST_CHECKED) {
        SetStatus(dialog, L"Check the consent box to enable nearby unlocking.");
        SetFocus(GetDlgItem(dialog, IDC_CONSENT));
        return;
    }

    const HWND password_field = GetDlgItem(dialog, IDC_PASSWORD);
    const int length = GetWindowTextLengthW(password_field);
    const bool needs_password = !state.enrolled ||
        std::wcscmp(state.phone_key.data(), request.public_key_hex) != 0;
    if (length == 0 && needs_password) {
        SetStatus(dialog, L"Enter the Windows password for this account.");
        SetFocus(password_field);
        return;
    }
    if (length >= static_cast<int>(std::size(request.password))) {
        SetStatus(dialog, L"NearKey supports passwords up to 256 characters.");
        SetFocus(password_field);
        return;
    }

    const int copied = GetWindowTextW(password_field, request.password,
                                      static_cast<int>(std::size(request.password)));
    ClearPassword(dialog);
    if (copied != length) {
        SecureZeroMemory(request.password, sizeof(request.password));
        SetStatus(dialog, L"The password could not be read. Try again.");
        return;
    }

    nearkey::Response response{};
    const bool delivered = nearkey::CallPipe(nearkey::kSettingsPipe, request, response,
                                             kSettingsTimeoutMs);
    SecureZeroMemory(request.password, sizeof(request.password));
    if (!delivered) {
        SetStatus(dialog, L"The NearKey service could not be reached. Check that it is running.");
        return;
    }
    if (response.code == nearkey::Code::Invalid) {
        SetStatus(dialog, L"The phone key is invalid. Copy it again from the Android app.");
        return;
    }
    if (response.code == nearkey::Code::PasswordRejected) {
        SetStatus(dialog, L"Windows did not accept the account password. Enter the password you use for this account.");
        SetFocus(password_field);
        return;
    }
    if (response.code == nearkey::Code::Denied) {
        SetStatus(dialog, L"This session is not allowed to enable NearKey.");
        return;
    }
    if (response.code != nearkey::Code::Ok) {
        SetStatus(dialog, L"NearKey could not save the settings.");
        return;
    }

    // SaveConfig confirms success. Use only the values that were sent, since
    // commands other than GetConfig need not return the stored configuration.
    response.near_dbm = request.near_dbm;
    response.autolock = request.autolock;
    wcscpy_s(response.public_key_hex, request.public_key_hex);
    FinishConnectionCheck(dialog, state);
    ShowEnrollment(dialog, state, response);
    ShowAccount(dialog, state, L"Saved");
    if (needs_password) CheckConnection(dialog, state, true);
    else SetStatus(dialog, L"Changes saved. Use Test connection to check your phone.");
}

void RemoveEnrollment(HWND dialog, SettingsState& state) {
    ClearPassword(dialog);
    nearkey::Request request{};
    request.command = nearkey::Command::RemoveConfig;
    request.session_id = state.session_id;
    nearkey::Response response{};
    if (!nearkey::CallPipe(nearkey::kSettingsPipe, request, response, kSettingsTimeoutMs) ||
        response.code != nearkey::Code::Ok) {
        SetStatus(dialog, L"NearKey could not disable this enrollment.");
        return;
    }
    FinishConnectionCheck(dialog, state);
    ShowEnrollment(dialog, state, nearkey::Response{});
    ShowAccount(dialog, state, L"Off");
    SetStatus(dialog, L"Enrollment removed.");
}

void InitializeDialog(HWND dialog, SettingsState& state) {
    state.high_contrast = IsHighContrast();
    UpdateFonts(dialog, state, GetDpiForWindow(dialog));
    SendDlgItemMessageW(dialog, IDC_PHONE_KEY, EM_SETLIMITTEXT, 512, 0);
    SendDlgItemMessageW(dialog, IDC_PASSWORD, EM_SETLIMITTEXT,
                        std::size(nearkey::Request{}.password), 0);
    SendDlgItemMessageW(dialog, IDC_RSSI, EM_SETLIMITTEXT, 8, 0);
    ShowEnrollment(dialog, state, nearkey::Response{});

    if (!GetConsoleAccount(state)) {
        SetDlgItemTextW(dialog, IDC_ACCOUNT, L"Sign in at this PC with a local Windows account.");
        for (const int control : {IDC_PHONE_KEY, IDC_RSSI, IDC_AUTO_LOCK,
                                  IDC_PASSWORD, IDC_CONSENT, IDC_ENROLL}) {
            EnableWindow(GetDlgItem(dialog, control), FALSE);
        }
        return;
    }

    ShowAccount(dialog, state, L"Account");
    nearkey::Request request{};
    request.command = nearkey::Command::GetConfig;
    request.session_id = state.session_id;
    nearkey::Response response{};
    if (!nearkey::CallPipe(nearkey::kSettingsPipe, request, response, kSettingsTimeoutMs)) {
        SetStatus(dialog, L"The NearKey service could not be reached. Check that it is running.");
        return;
    }
    if (response.code == nearkey::Code::Ok) {
        ShowEnrollment(dialog, state, response);
        ShowAccount(dialog, state, L"Saved");
    } else if (response.code == nearkey::Code::Unavailable) {
        ShowAccount(dialog, state, L"Off");
    } else {
        SetStatus(dialog, L"NearKey could not read settings for this session.");
    }
}

INT_PTR CALLBACK DialogProc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_INITDIALOG) {
        auto* state = reinterpret_cast<SettingsState*>(lparam);
        SetWindowLongPtrW(dialog, DWLP_USER, reinterpret_cast<LONG_PTR>(state));
        InitializeDialog(dialog, *state);
        return TRUE;
    }
    if (message == WM_CLOSE) {
        ClearPassword(dialog);
        EndDialog(dialog, 0);
        return TRUE;
    }
    auto* state = reinterpret_cast<SettingsState*>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (!state) return FALSE;
    if (message == WM_TIMER && wparam == kConnectionTimer) {
        CheckConnection(dialog, *state, false);
        return TRUE;
    }
    if (message == WM_DPICHANGED) UpdateFonts(dialog, *state, HIWORD(wparam));
    if (message == WM_SYSCOLORCHANGE || message == WM_SETTINGCHANGE) {
        state->high_contrast = IsHighContrast();
        RedrawWindow(dialog, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }
    if (!state->high_contrast && message == WM_CTLCOLORDLG)
        return reinterpret_cast<INT_PTR>(GetStockObject(WHITE_BRUSH));
    if (!state->high_contrast && message == WM_CTLCOLORSTATIC)
        return ColorLabel(reinterpret_cast<HDC>(wparam), GetDlgCtrlID(reinterpret_cast<HWND>(lparam)));
    if (message != WM_COMMAND) return FALSE;
    switch (LOWORD(wparam)) {
        case IDC_ENROLL:
            EditEnrollment(dialog, *state);
            return TRUE;
        case IDC_TEST_CONNECTION:
            CheckConnection(dialog, *state, true);
            return TRUE;
        case IDC_DISABLE:
            RemoveEnrollment(dialog, *state);
            return TRUE;
        case IDCANCEL:
            ClearPassword(dialog);
            EndDialog(dialog, 0);
            return TRUE;
        default:
            return FALSE;
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    SettingsState state{};
    const INT_PTR result = DialogBoxParamW(instance, MAKEINTRESOURCEW(IDD_SETTINGS),
                                            nullptr, DialogProc,
                                            reinterpret_cast<LPARAM>(&state));
    if (result == -1) {
        MessageBoxW(nullptr, L"NearKey settings could not open.", L"NearKey", MB_OK | MB_ICONERROR);
        return 1;
    }
    return static_cast<int>(result);
}
