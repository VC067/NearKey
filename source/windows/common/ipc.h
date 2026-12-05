#pragma once

#include <windows.h>
#include <cstdint>

namespace nearkey {
inline constexpr wchar_t kProviderPipe[] = LR"(\\.\pipe\NearKey.Provider.v1)";
inline constexpr wchar_t kSettingsPipe[] = LR"(\\.\pipe\NearKey.Settings.v1)";
inline constexpr uint32_t kProtocolVersion = 1;
inline constexpr int kDefaultNearDbm = -65;
inline constexpr wchar_t kServiceName[] = L"NearKey";

enum class Command : uint32_t {
    Probe = 1, Consume = 2, GetConfig = 3, SaveConfig = 4, RemoveConfig = 5,
    TestConnection = 6, ConnectionStatus = 7, RequestPhone = 8
};
enum class Code : uint32_t {
    Unavailable = 0, Ok = 1, Invalid = 2, Denied = 3, Failed = 4,
    WaitingForPhone = 5, Approving = 6, Connected = 7, PhoneNotVerified = 8,
    BluetoothUnavailable = 9, PhoneNotSeen = 10, PasswordRejected = 11, ReadyForRequest = 12
};

enum class GrantSource : uint16_t { None = 0, Phone = 1, Desktop = 2 };

struct Request {
    uint32_t version = kProtocolVersion;
    Command command{};
    uint32_t session_id{};
    int32_t near_dbm = kDefaultNearDbm;
    uint32_t autolock{};
    wchar_t sid[192]{};
    wchar_t account[257]{};
    wchar_t password[257]{};
    wchar_t public_key_hex[129]{};
    GrantSource grant_source{};
};

struct Response {
    uint32_t version = kProtocolVersion;
    Code code{};
    int32_t near_dbm = kDefaultNearDbm;
    uint32_t autolock{};
    wchar_t sid[192]{};
    wchar_t account[257]{};
    wchar_t password[257]{};
    wchar_t public_key_hex[129]{};
    GrantSource grant_source{};
};

// The grant source occupies the v1 packet's trailing alignment bytes.
static_assert(sizeof(Request) == 1692);
static_assert(sizeof(Response) == 1688);

bool CallPipe(const wchar_t* path, const Request& request, Response& response,
              DWORD timeout_ms = 250) noexcept;
}
