#pragma once

#include <windows.h>
#include <memory>
#include <utility>

namespace nearkey {
struct HandleCloser {
    void operator()(void* handle) const noexcept {
        if (handle && handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
    }
};
using UniqueHandle = std::unique_ptr<void, HandleCloser>;

inline UniqueHandle TakeHandle(HANDLE handle) noexcept {
    return UniqueHandle(handle == INVALID_HANDLE_VALUE ? nullptr : handle);
}

template<class T> class WipeOnExit {
public:
    explicit WipeOnExit(T& value) noexcept : value_(value) {}
    ~WipeOnExit() { SecureZeroMemory(&value_, sizeof(value_)); }
    WipeOnExit(const WipeOnExit&) = delete;
    WipeOnExit& operator=(const WipeOnExit&) = delete;
private:
    T& value_;
};

inline bool IsSystemToken(HANDLE token) noexcept {
    alignas(TOKEN_USER) BYTE storage[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
    DWORD size = 0;
    return GetTokenInformation(token, TokenUser, storage, sizeof(storage), &size) &&
        IsWellKnownSid(reinterpret_cast<TOKEN_USER*>(storage)->User.Sid, WinLocalSystemSid);
}

template<size_t N>
inline bool IsTerminated(const wchar_t (&value)[N]) noexcept {
    for (wchar_t ch : value) if (ch == L'\0') return true;
    return false;
}
}
