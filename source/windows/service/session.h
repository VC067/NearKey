#pragma once

#include "../common/handles.h"

namespace nearkey {
enum class SessionStatus { Unavailable, Unlocked, Locked };
struct LocalSession {
    DWORD id = 0xffffffff;
    SessionStatus status{};
    wchar_t sid[192]{};
    wchar_t account[257]{};
    UniqueHandle token;
};
LocalSession QueryLocalSession() noexcept;
bool ValidatePassword(const LocalSession& session, const wchar_t* password) noexcept;
bool StartLockHelper(const LocalSession& session) noexcept;
int RunLockHelper() noexcept;
}
