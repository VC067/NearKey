#include "../ble/ble_client.h"
#include "../common/handles.h"
#include "config.h"
#include "lock_policy.h"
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

constexpr auto kGrantLifetime = 850ms;
constexpr auto kPresenceLifetime = 250ms;
constexpr auto kProofDeadline = 2s;
constexpr auto kManualHold = 3s;
constexpr auto kProofSpacing = 1200ms;
constexpr auto kBootstrapSpacing = 3s;
constexpr auto kOwnLockWindow = 2s;
constexpr auto kInitialRevision = 1u;

struct Enrollment {
    PublicKey key{};
    wchar_t sid[192]{};
    int near_dbm = -55;
    bool autolock = false;
};

struct SharedState {
    std::mutex mutex;
    Enrollment enrollment{};
    uint64_t revision = kInitialRevision;
    uint64_t epoch = 0;
    Time grant_until{};
    Time presence_until{};
    Time last_lock_event{};
    DWORD grant_session = 0xffffffff;

    void Revoke() noexcept {
        grant_until = {};
        presence_until = {};
        grant_session = 0xffffffff;
    }

    bool HasGrant(DWORD session, Time now) const noexcept {
        return grant_session == session && now < grant_until && now < presence_until;
    }

    void SetEnrollment(const Configuration& value) noexcept {
        enrollment = {};
        StringCchCopyW(enrollment.sid, _countof(enrollment.sid), value.sid);
        enrollment.key = value.public_key;
        enrollment.near_dbm = value.near_dbm;
        enrollment.autolock = value.autolock != 0;
        ++revision;
        Revoke();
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
        response.code = Code::Denied;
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

void ProviderRequest(const Request& request, Response& response, SharedState& state) noexcept {
    if (request.command != Command::Probe && request.command != Command::Consume) return;
    std::lock_guard guard(state.mutex);
    if (!state.HasGrant(request.session_id, Clock::now())) return;
    const auto session = QueryLocalSession();
    if (session.status != SessionStatus::Locked || session.id != state.grant_session ||
        lstrcmpW(session.sid, state.enrollment.sid) != 0) return;
    if (request.command == Command::Probe) {
        StringCchCopyW(response.sid, _countof(response.sid), session.sid);
        response.code = Code::Ok;
        return;
    }
    if (!IsTerminated(request.sid) || lstrcmpW(request.sid, session.sid) != 0) return;
    const auto deadline = (std::min)(state.grant_until, state.presence_until);
    state.Revoke();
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
    response.code = Code::Ok;
}

void HandleRequest(const Request& request, Response& response, bool settings, void* context) noexcept {
    auto& state = *static_cast<SharedState*>(context);
    if (settings) SettingsRequest(request, response, state);
    else ProviderRequest(request, response, state);
}

bool ProvePhone(BleClient& radio, const PublicKey& key) noexcept {
    Nonce nonce{};
    if (!GenerateNonce(nonce)) return false;
    const auto deadline = Clock::now() + kProofDeadline;
    const auto proof = radio.Exchange(nonce, kProofDeadline);
    if (!proof || Clock::now() >= deadline || !VerifySignature(key, nonce, *proof)) return false;
    return radio.MarkAuthenticated() && radio.AuthenticatedNear();
}

void Monitor(HANDLE stop, SharedState& state) {
    Configuration config{};
    {
        WipeOnExit erase(config);
        if (LoadConfiguration(config) == LoadResult::Loaded) {
            std::lock_guard guard(state.mutex);
            if (state.revision == kInitialRevision) state.SetEnrollment(config);
        }
    }
    std::unique_ptr<BleClient> radio;
    Enrollment enrollment{};
    LockPolicy policy;
    uint64_t revision = 0;
    uint64_t epoch = 0;
    Time seen_lock_event{};
    SessionStatus previous{};
    DWORD previous_id = 0xffffffff;
    Time next_proof{}, own_lock_until{}, locked_at{}, next_start{}, next_lock_attempt{};
    bool attempted = false, own_lock = false;

    do {
        const auto now = Clock::now();
        Time lock_event{};
        {
            std::lock_guard guard(state.mutex);
            lock_event = state.last_lock_event;
            if (state.revision != revision) {
                revision = state.revision;
                enrollment = state.enrollment;
                if (radio) radio->Stop();
                radio.reset();
                policy.Reset();
                previous = SessionStatus::Unavailable;
                own_lock_until = {};
                next_start = {};
                next_lock_attempt = {};
                attempted = false;
            }
            epoch = state.epoch;
        }
        if (!enrollment.sid[0]) continue;
        if ((!radio || !radio->IsHealthy()) && now >= next_start) {
            {
                std::lock_guard guard(state.mutex);
                state.Revoke();
            }
            if (radio) radio->Stop();
            radio = std::make_unique<BleClient>(enrollment.near_dbm);
            policy.ObserveDisconnect();
            previous = SessionStatus::Unavailable;
            own_lock_until = {};
            next_start = now + 5s;
            if (!radio->Start()) continue;
        }
        if (!radio || !radio->IsHealthy()) {
            std::lock_guard guard(state.mutex);
            state.Revoke();
            continue;
        }

        const auto session = QueryLocalSession();
        const auto status = lstrcmpW(session.sid, enrollment.sid) == 0 ?
            session.status : SessionStatus::Unavailable;
        if (status == SessionStatus::Unavailable ||
            (previous_id != 0xffffffff && previous_id != session.id)) {
            if (previous != SessionStatus::Unavailable) {
                radio->Reset();
                policy.Reset();
                std::lock_guard guard(state.mutex);
                state.Revoke();
            }
            previous = SessionStatus::Unavailable;
            previous_id = 0xffffffff;
            own_lock_until = {};
            continue;
        }

        if (status == SessionStatus::Unlocked) {
            if (previous != SessionStatus::Unlocked) {
                std::lock_guard guard(state.mutex);
                state.Revoke();
                if (previous == SessionStatus::Locked) {
                    policy.Reset();
                    attempted = false;
                    own_lock_until = {};
                }
                next_proof = {};
            }
            if (now >= next_proof && radio->Near() && !radio->AuthenticatedNear()) {
                next_proof = now + kBootstrapSpacing;
                ProvePhone(*radio, enrollment.key);
            }
            auto confirmed = QueryLocalSession();
            if (confirmed.id != session.id || confirmed.status != SessionStatus::Unlocked) {
                previous = SessionStatus::Unlocked;
                previous_id = session.id;
                continue;
            }
            policy.ObserveUnlocked(radio->AuthenticatedNear());
            if (enrollment.autolock && radio->Away() && now >= next_lock_attempt) {
                next_lock_attempt = now + 5s;
                if (StartLockHelper(confirmed)) own_lock_until = Clock::now() + kOwnLockWindow;
            }
        } else {
            if (previous != SessionStatus::Locked || lock_event != seen_lock_event) {
                policy.ObserveLocked();
                seen_lock_event = lock_event;
                own_lock = now < own_lock_until;
                locked_at = lock_event > now - 500ms ? lock_event : now;
                attempted = false;
                next_proof = {};
            }
            if (attempted) {
                const bool still_near = radio->AuthenticatedNear();
                std::lock_guard guard(state.mutex);
                if (state.grant_session == session.id && state.grant_until > now) {
                    if (still_near) state.presence_until = now + kPresenceLifetime;
                    else state.Revoke();
                }
            }
            const bool ready = policy.MayChallenge(radio->Near(),
                own_lock || radio->ObservedDeparture(locked_at));
            if (ready && !attempted && now >= next_proof && now >= locked_at + (own_lock ? 0s : kManualHold)) {
                next_proof = now + kProofSpacing;
                if (ProvePhone(*radio, enrollment.key)) {
                    const auto current = QueryLocalSession();
                    std::lock_guard guard(state.mutex);
                    if (state.revision == revision && state.epoch == epoch &&
                        current.id == session.id && current.status == SessionStatus::Locked &&
                        lstrcmpW(current.sid, enrollment.sid) == 0 && radio->AuthenticatedNear()) {
                        state.grant_session = current.id;
                        const auto verified_at = Clock::now();
                        state.grant_until = verified_at + kGrantLifetime;
                        state.presence_until = verified_at + kPresenceLifetime;
                        attempted = true;
                    }
                }
            }
        }
        previous = status;
        previous_id = session.id;
    } while (WaitForSingleObject(stop, 125) == WAIT_TIMEOUT);

    if (radio) radio->Stop();
    std::lock_guard guard(state.mutex);
    state.Revoke();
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
    } else if (control == SERVICE_CONTROL_SESSIONCHANGE || control == SERVICE_CONTROL_POWEREVENT) {
        std::lock_guard guard(context.state.mutex);
        ++context.state.epoch;
        context.state.Revoke();
        if (control == SERVICE_CONTROL_SESSIONCHANGE && event == WTS_SESSION_LOCK && event_data) {
            const auto* notification = static_cast<WTSSESSION_NOTIFICATION*>(event_data);
            if (notification->dwSessionId == WTSGetActiveConsoleSessionId())
                context.state.last_lock_event = Clock::now();
        }
        if (control == SERVICE_CONTROL_POWEREVENT &&
            (event == PBT_APMSUSPEND || event == PBT_APMRESUMEAUTOMATIC)) {
            ++context.state.revision;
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
