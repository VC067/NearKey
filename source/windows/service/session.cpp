#include "session.h"

#include <sddl.h>
#include <strsafe.h>
#include <wtsapi32.h>

namespace nearkey {
namespace {
bool ReadTokenSid(HANDLE token, wchar_t (&sid)[192], wchar_t (*account)[257]) noexcept {
    alignas(TOKEN_USER) BYTE storage[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
    DWORD size = 0;
    if (!GetTokenInformation(token, TokenUser, storage, sizeof(storage), &size)) return false;
    const auto user = reinterpret_cast<TOKEN_USER*>(storage);
    if (account) {
        wchar_t domain[257]{};
        wchar_t machine[MAX_COMPUTERNAME_LENGTH + 1]{};
        DWORD account_size = _countof(*account), domain_size = _countof(domain);
        DWORD machine_size = _countof(machine);
        SID_NAME_USE kind{};
        if (!LookupAccountSidW(nullptr, user->User.Sid, *account, &account_size,
                domain, &domain_size, &kind) || kind != SidTypeUser ||
            !GetComputerNameW(machine, &machine_size) ||
            CompareStringOrdinal(machine, -1, domain, -1, TRUE) != CSTR_EQUAL) return false;
    }
    wchar_t* string_sid = nullptr;
    if (!ConvertSidToStringSidW(user->User.Sid, &string_sid)) return false;
    const bool copied = SUCCEEDED(StringCchCopyW(sid, _countof(sid), string_sid));
    LocalFree(string_sid);
    return copied;
}
}

LocalSession QueryLocalSession() noexcept {
    LocalSession result{};
    const DWORD id = WTSGetActiveConsoleSessionId();
    if (id == 0xffffffff) return result;

    LPWSTR buffer = nullptr;
    DWORD size = 0;
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, id, WTSSessionInfoEx,
                                      &buffer, &size)) return result;
    long lock = WTS_SESSIONSTATE_UNKNOWN;
    if (size >= sizeof(WTSINFOEXW)) {
        const auto* info = reinterpret_cast<const WTSINFOEXW*>(buffer);
        if (info->Level == 1 && info->Data.WTSInfoExLevel1.SessionId == id &&
            info->Data.WTSInfoExLevel1.SessionState == WTSActive) {
            lock = info->Data.WTSInfoExLevel1.SessionFlags;
        }
    }
    WTSFreeMemory(buffer);
    if (lock != WTS_SESSIONSTATE_LOCK && lock != WTS_SESSIONSTATE_UNLOCK) return result;

    HANDLE raw_token = nullptr;
    if (!WTSQueryUserToken(id, &raw_token)) return result;
    auto token = TakeHandle(raw_token);
    if (!ReadTokenSid(token.get(), result.sid, &result.account) ||
        id != WTSGetActiveConsoleSessionId()) return {};
    result.id = id;
    result.status = lock == WTS_SESSIONSTATE_LOCK ? SessionStatus::Locked : SessionStatus::Unlocked;
    result.token = std::move(token);
    return result;
}

bool ValidatePassword(const LocalSession& session, const wchar_t* password) noexcept {
    if (!password[0] || !session.account[0]) return false;
    HANDLE raw_token = nullptr;
    if (!LogonUserW(session.account, L".", password, LOGON32_LOGON_INTERACTIVE,
                    LOGON32_PROVIDER_DEFAULT, &raw_token)) return false;
    const auto token = TakeHandle(raw_token);
    wchar_t sid[192]{};
    return ReadTokenSid(token.get(), sid, nullptr) && lstrcmpW(sid, session.sid) == 0;
}

bool StartLockHelper(const LocalSession& session) noexcept {
    wchar_t path[MAX_PATH]{};
    const auto length = GetModuleFileNameW(nullptr, path, _countof(path));
    if (!length || length >= _countof(path) || !session.token ||
        session.id != WTSGetActiveConsoleSessionId()) return false;
    wchar_t command[MAX_PATH + 24]{};
    if (FAILED(StringCchPrintfW(command, _countof(command), L"\"%s\" --lock-session", path))) return false;

    wchar_t desktop[] = L"winsta0\\default";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.lpDesktop = desktop;
    PROCESS_INFORMATION child{};
    if (!CreateProcessAsUserW(session.token.get(), path, command, nullptr, nullptr, FALSE,
                              CREATE_NO_WINDOW, nullptr, nullptr, &startup, &child)) return false;
    CloseHandle(child.hThread);
    const auto process = TakeHandle(child.hProcess);
    DWORD result = 1;
    return WaitForSingleObject(process.get(), 300) == WAIT_OBJECT_0 &&
        GetExitCodeProcess(process.get(), &result) && result == 0;
}

int RunLockHelper() noexcept {
    DWORD id = 0xffffffff;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &id) || id == 0xffffffff ||
        id != WTSGetActiveConsoleSessionId()) return 1;
    return LockWorkStation() ? 0 : 1;
}
}
