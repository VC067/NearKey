#include "../ble/ble_client.h"
#include "../common/handles.h"
#include "config.h"
#include "phone_request.h"
#include "unlock_grant.h"
#include "pipe_server.h"
#include "session.h"

#include <algorithm>
#include <chrono>
#include <dbt.h>
#include <mutex>
#include <roapi.h>
#include <strsafe.h>
#include <string_view>
#include <thread>
#include <utility>
#include <wtsapi32.h>

namespace nearkey {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;

constexpr auto kProofDeadline = 25s;
constexpr auto kProofSpacing = 1s;
constexpr auto kConnectionWindow = 50s;

struct Enrollment {
    PublicKey key{};
    wchar_t sid[192]{};
    int near_dbm = kDefaultNearDbm;
    bool autolock = false;
};

struct SharedState {
    std::mutex mutex;
    Enrollment enrollment{};
    uint64_t revision = 1;
    uint64_t epoch = 0;
    bool suspended = false;
    UnlockGrant grant;
    GrantSource grant_source = GrantSource::None;
    PhoneRequest phone_request;
    uint64_t test_id = 0;
    Time test_until{};
    Code test_status = Code::Unavailable;

    void CancelTest() noexcept {
        ++test_id;
        test_until = {};
        test_status = Code::Unavailable;
    }

    Code TestStatus(Time now) noexcept {
        if ((test_status == Code::WaitingForPhone || test_status == Code::Approving) &&
            now >= test_until) test_status = Code::PhoneNotSeen;
        return test_status;
    }

    void SetEnrollment(const Configuration& value) noexcept {
        enrollment = {};
        StringCchCopyW(enrollment.sid, _countof(enrollment.sid), value.sid);
        enrollment.key = value.public_key;
        enrollment.near_dbm = value.near_dbm;
        enrollment.autolock = value.autolock != 0;
        ++revision;
        grant.Revoke();
        phone_request.Cancel();
        CancelTest();
    }
};

void FillSettings(const Configuration& config, Response& response) noexcept {
    response.near_dbm = config.near_dbm;
    response.autolock = config.autolock;
    StringCchCopyW(response.sid, _countof(response.sid), config.sid);
    StringCchCopyW(response.account, _countof(response.account), config.account);
    FormatPublicKey(config.public_key, response.public_key_hex);
    response.code = Code::Ok;
}

void SettingsRequest(const Request& request, Response& response, SharedState& state) noexcept {
    const auto session = QueryLocalSession();
    if (session.status != SessionStatus::Unlocked || request.session_id != session.id) {
        response.code = Code::Denied;
        return;
    }
    Configuration config{};
    WipeOnExit erase(config);
    const auto loaded = LoadConfiguration(config);
    if (loaded == LoadResult::Loaded && lstrcmpW(session.sid, config.sid) != 0) {
        response.code = Code::Denied;
        return;
    }
    if (request.command == Command::GetConfig) {
        if (loaded == LoadResult::Loaded) FillSettings(config, response);
        else if (loaded == LoadResult::Error) response.code = Code::Failed;
        else {
            StringCchCopyW(response.sid, _countof(response.sid), session.sid);
            StringCchCopyW(response.account, _countof(response.account), session.account);
        }
        return;
    }
    if (request.command == Command::TestConnection || request.command == Command::ConnectionStatus) {
        if (loaded != LoadResult::Loaded) return;
        std::lock_guard guard(state.mutex);
        if (state.suspended || lstrcmpW(state.enrollment.sid, session.sid) != 0) return;
        if (request.command == Command::TestConnection) {
            ++state.test_id;
            state.test_until = Clock::now() + kConnectionWindow;
            state.test_status = Code::WaitingForPhone;
        }
        response.code = state.TestStatus(Clock::now());
        return;
    }
    if (request.command == Command::RemoveConfig) {
        std::lock_guard guard(state.mutex);
        if (!RemoveConfiguration()) {
            response.code = Code::Failed;
            return;
        }
        state.SetEnrollment(Configuration{});
        response.code = Code::Ok;
        return;
    }

    if (request.command != Command::SaveConfig || request.near_dbm < -85 ||
        request.near_dbm > -35 || request.autolock > 1 || !IsTerminated(request.password) ||
        !IsTerminated(request.public_key_hex)) {
        response.code = Code::Invalid;
        return;
    }
    PublicKey key{};
    if (!ParsePublicKey(request.public_key_hex, key)) {
        response.code = Code::Invalid;
        return;
    }
    const bool settings_only = !request.password[0] && loaded == LoadResult::Loaded &&
        config.public_key == key;
    if (!settings_only && !ValidatePassword(session, request.password)) {
        response.code = Code::PasswordRejected;
        return;
    }
    const auto current = QueryLocalSession();
    if (current.status != SessionStatus::Unlocked || current.id != session.id ||
        lstrcmpW(current.sid, session.sid) != 0) {
        response.code = Code::Denied;
        return;
    }
    StringCchCopyW(config.sid, _countof(config.sid), session.sid);
    StringCchCopyW(config.account, _countof(config.account), session.account);
    if (!settings_only) StringCchCopyW(config.password, _countof(config.password), request.password);
    config.public_key = key;
    config.near_dbm = request.near_dbm;
    config.autolock = request.autolock;
    std::lock_guard guard(state.mutex);
    if (!ProtectConfiguration(config)) {
        response.code = Code::Failed;
        return;
    }
    state.SetEnrollment(config);
    FillSettings(config, response);
}

Code PhoneStatus(PhoneRequest::Phase phase) noexcept {
    switch (phase) {
    case PhoneRequest::Phase::Idle: return Code::ReadyForRequest;
    case PhoneRequest::Phase::Waiting: return Code::WaitingForPhone;
    case PhoneRequest::Phase::Approving: return Code::Approving;
    case PhoneRequest::Phase::Failed: return Code::PhoneNotSeen;
    }
    return Code::Unavailable;
}

void ProviderRequest(const Request& request, Response& response, SharedState& state) noexcept {
    if (request.command != Command::Probe && request.command != Command::Consume &&
        request.command != Command::RequestPhone) return;
    std::lock_guard guard(state.mutex);
    if (state.suspended || !state.enrollment.sid[0]) return;
    const auto session = QueryLocalSession();
    if (session.status != SessionStatus::Locked || session.id != request.session_id ||
        lstrcmpW(session.sid, state.enrollment.sid) != 0) return;
    if (request.command != Command::Probe &&
        (!IsTerminated(request.sid) || lstrcmpW(request.sid, session.sid) != 0)) return;

    const auto now = Clock::now();
    const bool granted = state.grant.Available(session.id, now);
    if (request.command != Command::Consume) {
        StringCchCopyW(response.sid, _countof(response.sid), session.sid);
        if (granted) {
            response.grant_source = state.grant_source;
            response.code = Code::Ok;
        } else {
            if (request.command == Command::RequestPhone) state.phone_request.Start(session.id, now);
            response.code = PhoneStatus(state.phone_request.Status(session.id, now));
        }
        return;
    }
    const auto grant_source = state.grant_source;
    // A phone-first tile must never consume a newer desktop-request grant.
    const bool legacy_phone = request.grant_source == GrantSource::None &&
        grant_source == GrantSource::Phone;
    if (!granted || (!legacy_phone && request.grant_source != grant_source)) return;
    const auto deadline = state.grant.Take(session.id, now);
    if (deadline == Time{}) return;
    Configuration config{};
    WipeOnExit erase(config);
    if (LoadConfiguration(config) != LoadResult::Loaded ||
        lstrcmpW(config.sid, session.sid) != 0 || config.public_key != state.enrollment.key ||
        lstrcmpW(config.account, session.account) != 0 || Clock::now() >= deadline) return;
    const auto current = QueryLocalSession();
    if (current.status != SessionStatus::Locked || current.id != session.id ||
        lstrcmpW(current.sid, session.sid) != 0 || Clock::now() >= deadline) return;

    StringCchCopyW(response.sid, _countof(response.sid), session.sid);
    StringCchCopyW(response.account, _countof(response.account), session.account);
    StringCchCopyW(response.password, _countof(response.password), config.password);
    response.grant_source = grant_source;
    response.code = Code::Ok;
}

void HandleRequest(const Request& request, Response& response, bool settings, void* context) noexcept {
    auto& state = *static_cast<SharedState*>(context);
    if (settings) SettingsRequest(request, response, state);
    else ProviderRequest(request, response, state);
}

struct ExchangeContext {
    enum class Kind { PhoneFirst, ConnectionTest, DesktopRequest };

    SharedState& state;
    HANDLE stop;
    uint64_t revision;
    uint64_t epoch;
    uint64_t id = 0;
    uint32_t session = UINT32_MAX;
    Kind kind = Kind::PhoneFirst;
    Time deadline{};

    bool Current() const noexcept {
        if (state.suspended || state.revision != revision || state.epoch != epoch) return false;
        if (kind == Kind::ConnectionTest) {
            return state.test_id == id && state.TestStatus(Clock::now()) == Code::Approving;
        }
        if (kind == Kind::DesktopRequest) {
            return state.phone_request.Approving(session, id, Clock::now());
        }
        return true;
    }
};

bool CancelExchange(void* opaque) noexcept {
    const auto& attempt = *static_cast<ExchangeContext*>(opaque);
    if (WaitForSingleObject(attempt.stop, 0) != WAIT_TIMEOUT) return true;
    std::lock_guard guard(attempt.state.mutex);
    return !attempt.Current();
}

bool ProvePhone(BleClient& radio, const PublicKey& key, ExchangeContext& attempt) noexcept {
    Nonce nonce{};
    if (!GenerateNonce(nonce)) return false;
    const bool desktop = attempt.kind == ExchangeContext::Kind::DesktopRequest;
    const auto timeout = std::chrono::ceil<std::chrono::milliseconds>(attempt.deadline - Clock::now());
    const auto initiator = desktop ? BleClient::Initiator::Desktop : BleClient::Initiator::Phone;
    const auto purpose = desktop ? ProofPurpose::DesktopInitiated : ProofPurpose::PhoneInitiated;
    const auto recipient = desktop ? std::span<const std::uint8_t>(key).first(16) :
        std::span<const std::uint8_t>();
    const auto proof = radio.Exchange(nonce, timeout, CancelExchange, &attempt, initiator, recipient);
    if (!proof || Clock::now() >= attempt.deadline || !VerifySignature(key, nonce, *proof, purpose)) {
        return false;
    }
    return radio.MarkAuthenticated() && radio.AuthenticatedNear(true);
}

void Monitor(HANDLE stop, SharedState& state) {
    std::unique_ptr<BleClient> radio;
    Enrollment enrollment{};
    uint64_t revision = 0;
    DWORD previous_id = UINT32_MAX;
    Time next_proof{}, next_start{}, next_lock_attempt{};

    do {
        const auto now = Clock::now();
        ExchangeContext attempt{state, stop, revision, 0};
        bool refresh_radio;
        bool suspended;
        bool test_waiting;
        uint64_t test_id;
        {
            std::lock_guard guard(state.mutex);
            refresh_radio = state.revision != revision;
            revision = state.revision;
            if (refresh_radio) enrollment = state.enrollment;
            attempt.revision = revision;
            attempt.epoch = state.epoch;
            test_id = state.test_id;
            test_waiting = state.TestStatus(now) == Code::WaitingForPhone;
            suspended = state.suspended;
        }
        if (refresh_radio) {
            radio.reset();
            previous_id = UINT32_MAX;
            next_proof = next_start = next_lock_attempt = {};
        }
        if (suspended || !enrollment.sid[0]) continue;

        if ((!radio || !radio->IsHealthy()) && now >= next_start) {
            radio = std::make_unique<BleClient>(enrollment.near_dbm);
            next_start = now + 3s;
            radio->Start();
        }
        if (!radio || !radio->IsHealthy()) {
            std::lock_guard guard(state.mutex);
            state.grant.Revoke();
            if (test_waiting && test_id == state.test_id && now + 3s >= state.test_until)
                state.test_status = Code::BluetoothUnavailable;
            continue;
        }

        const auto session = QueryLocalSession();
        if (session.status == SessionStatus::Unavailable || lstrcmpW(session.sid, enrollment.sid) != 0) {
            if (previous_id != UINT32_MAX) radio->Reset();
            previous_id = UINT32_MAX;
            std::lock_guard guard(state.mutex);
            state.grant.Revoke();
            if (state.epoch == attempt.epoch) state.phone_request.Cancel();
            continue;
        }
        if (previous_id != UINT32_MAX && previous_id != session.id) radio->Reset();
        previous_id = session.id;
        const bool locked = session.status == SessionStatus::Locked;

        bool granted = false;
        {
            std::lock_guard guard(state.mutex);
            if (locked) {
                state.grant.Observe(session.id, now, radio->AuthenticatedNear(true));
                granted = state.grant.Available(session.id, now);
            } else {
                state.grant.Revoke();
                if (state.epoch == attempt.epoch) state.phone_request.Cancel();
            }
        }

        if (!locked && enrollment.autolock && radio->Away() && now >= next_lock_attempt &&
            !test_waiting) {
            next_lock_attempt = now + 5s;
            StartLockHelper(session);
        }

        if (granted || now < next_proof || (!locked && !test_waiting)) continue;
        const bool phone_ready = radio->Ready();
        const bool desktop_ready = locked && radio->Requestable();
        if (!phone_ready && !desktop_ready) continue;
        {
            std::lock_guard guard(state.mutex);
            if (state.epoch != attempt.epoch || state.revision != revision || state.suspended) continue;
            const auto started_at = Clock::now();
            attempt.session = session.id;
            attempt.deadline = started_at + kProofDeadline;
            // An opt-in advertisement alone cannot start an exchange.
            if (desktop_ready && state.phone_request.Begin(session.id, started_at)) {
                attempt.kind = ExchangeContext::Kind::DesktopRequest;
                attempt.id = state.phone_request.Id();
                attempt.deadline = state.phone_request.Deadline();
            } else if (!phone_ready) {
                continue;
            } else if (!locked) {
                if (state.test_id != test_id || state.TestStatus(started_at) != Code::WaitingForPhone)
                    continue;
                attempt.kind = ExchangeContext::Kind::ConnectionTest;
                attempt.id = test_id;
                state.test_status = Code::Approving;
            }
        }
        next_proof = now + kProofSpacing;
        const bool verified = ProvePhone(*radio, enrollment.key, attempt);
        const auto confirmed = QueryLocalSession();
        std::lock_guard guard(state.mutex);
        if (!attempt.Current() || confirmed.id != session.id ||
            lstrcmpW(confirmed.sid, enrollment.sid) != 0 || confirmed.status != session.status) continue;
        if (attempt.kind == ExchangeContext::Kind::ConnectionTest) {
            state.test_status = verified ? Code::Connected : Code::PhoneNotVerified;
            continue;
        }
        const auto proof_finished = Clock::now();
        const bool desktop = attempt.kind == ExchangeContext::Kind::DesktopRequest;
        const bool phone_near = verified && radio->AuthenticatedNear(true) &&
            proof_finished < attempt.deadline;
        if (desktop) state.phone_request.Finish(session.id, attempt.id, proof_finished, phone_near);
        if (phone_near) {
            if (!desktop) state.phone_request.Cancel();
            state.grant.Offer(session.id, proof_finished);
            state.grant_source = desktop ? GrantSource::Desktop : GrantSource::Phone;
        }
    } while (WaitForSingleObject(stop, 125) == WAIT_TIMEOUT);

    if (radio) radio->Stop();
    std::lock_guard guard(state.mutex);
    state.grant.Revoke();
    state.phone_request.Cancel();
}

struct ServiceContext {
    SharedState state;
    UniqueHandle stop;
    SERVICE_STATUS_HANDLE registration = nullptr;
};

void ReportStatus(ServiceContext& context, DWORD current, DWORD error = NO_ERROR) noexcept {
    SERVICE_STATUS status{};
    status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    status.dwCurrentState = current;
    status.dwWin32ExitCode = error;
    if (current == SERVICE_RUNNING)
        status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN |
            SERVICE_ACCEPT_SESSIONCHANGE | SERVICE_ACCEPT_POWEREVENT;
    if (current == SERVICE_STOP_PENDING || current == SERVICE_START_PENDING)
        status.dwWaitHint = 5000;
    SetServiceStatus(context.registration, &status);
}

DWORD WINAPI HandleControl(DWORD control, DWORD event, void* event_data, void* payload) noexcept {
    auto& context = *static_cast<ServiceContext*>(payload);
    if (control == SERVICE_CONTROL_STOP || control == SERVICE_CONTROL_SHUTDOWN) {
        ReportStatus(context, SERVICE_STOP_PENDING);
        SetEvent(context.stop.get());
    } else if (control == SERVICE_CONTROL_SESSIONCHANGE) {
        const auto* session = static_cast<const WTSSESSION_NOTIFICATION*>(event_data);
        if (!session || (session->dwSessionId != WTSGetActiveConsoleSessionId() &&
                         event != WTS_CONSOLE_DISCONNECT)) return NO_ERROR;
        if (event == WTS_SESSION_LOCK || event == WTS_SESSION_UNLOCK ||
            event == WTS_SESSION_LOGON || event == WTS_SESSION_LOGOFF ||
            event == WTS_CONSOLE_CONNECT || event == WTS_CONSOLE_DISCONNECT) {
            std::lock_guard guard(context.state.mutex);
            ++context.state.epoch;
            context.state.grant.Revoke();
            context.state.phone_request.Cancel();
            context.state.CancelTest();
        }
    } else if (control == SERVICE_CONTROL_POWEREVENT) {
        std::lock_guard guard(context.state.mutex);
        if (event == PBT_APMSUSPEND || event == PBT_APMRESUMEAUTOMATIC ||
            (event == PBT_APMRESUMESUSPEND && context.state.suspended)) {
            context.state.suspended = event == PBT_APMSUSPEND;
            ++context.state.epoch;
            ++context.state.revision;
            context.state.grant.Revoke();
            context.state.phone_request.Cancel();
            context.state.CancelTest();
        }
    } else if (control != SERVICE_CONTROL_INTERROGATE) {
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
    return NO_ERROR;
}

void WINAPI ServiceMain(DWORD, wchar_t**) noexcept {
    ServiceContext context;
    context.stop = TakeHandle(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    context.registration = RegisterServiceCtrlHandlerExW(kServiceName, HandleControl, &context);
    if (!context.registration) return;
    if (!context.stop) {
        ReportStatus(context, SERVICE_STOPPED, ERROR_NOT_ENOUGH_MEMORY);
        return;
    }
    const auto initialized = RoInitialize(RO_INIT_MULTITHREADED);
    if (FAILED(initialized)) {
        ReportStatus(context, SERVICE_STOPPED, ERROR_GEN_FAILURE);
        return;
    }
    {
        Configuration config{};
        WipeOnExit erase(config);
        std::lock_guard guard(context.state.mutex);
        if (LoadConfiguration(config) == LoadResult::Loaded) context.state.SetEnrollment(config);
    }
    ReportStatus(context, SERVICE_RUNNING);
    std::jthread provider;
    std::jthread settings;
    DWORD error = NO_ERROR;
    try {
        provider = std::jthread(ServePipe, kProviderPipe, false, context.stop.get(),
                                HandleRequest, &context.state);
        settings = std::jthread(ServePipe, kSettingsPipe, true, context.stop.get(),
                                HandleRequest, &context.state);
        Monitor(context.stop.get(), context.state);
    } catch (...) {
        error = ERROR_GEN_FAILURE;
    }
    SetEvent(context.stop.get());
    if (provider.joinable()) provider.join();
    if (settings.joinable()) settings.join();
    RoUninitialize();
    ReportStatus(context, SERVICE_STOPPED, error);
}
}
}

int wmain(int argc, wchar_t** argv) {
    using namespace nearkey;
    if (argc == 2 && std::wstring_view(argv[1]) == L"--lock-session") return RunLockHelper();
    if (argc != 1) return 1;
    SERVICE_TABLE_ENTRYW table[]{{const_cast<wchar_t*>(kServiceName), ServiceMain}, {nullptr, nullptr}};
    return StartServiceCtrlDispatcherW(table) ? 0 : 1;
}
