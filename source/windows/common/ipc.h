#pragma once

#include <windows.h>
#include <cstdint>

namespace nearkey {
inline constexpr wchar_t kProviderPipe[] = LR"(\\.\pipe\NearKey.Provider.v1)";
inline constexpr wchar_t kSettingsPipe[] = LR"(\\.\pipe\NearKey.Settings.v1)";
inline constexpr uint32_t kProtocolVersion = 1;
inline constexpr wchar_t kServiceName[] = L"NearKey";

enum class Command : uint32_t {
    Probe = 1, Consume = 2, GetConfig = 3, SaveConfig = 4, RemoveConfig = 5
};
enum class Code : uint32_t { Unavailable = 0, Ok = 1, Invalid = 2, Denied = 3, Failed = 4 };

struct Request {
    uint32_t version = kProtocolVersion;
    Command command{};
    uint32_t session_id{};
    int32_t near_dbm = -55;
    uint32_t autolock{};
    wchar_t sid[192]{};
    wchar_t account[257]{};
    wchar_t password[257]{};
    wchar_t public_key_hex[129]{};
};

struct Response {
    uint32_t version = kProtocolVersion;
    Code code{};
    int32_t near_dbm = -55;
    uint32_t autolock{};
    wchar_t sid[192]{};
    wchar_t account[257]{};
    wchar_t password[257]{};
    wchar_t public_key_hex[129]{};
};

bool CallPipe(const wchar_t* path, const Request& request, Response& response,
              DWORD timeout_ms = 250) noexcept;
}
