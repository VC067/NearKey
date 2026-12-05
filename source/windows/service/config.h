#pragma once

#include "../common/ipc.h"
#include "../security/protocol.h"

namespace nearkey {
struct Configuration {
    uint32_t version = kProtocolVersion;
    int32_t near_dbm = kDefaultNearDbm;
    uint32_t autolock{};
    wchar_t sid[192]{};
    wchar_t account[257]{};
    wchar_t password[257]{};
    PublicKey public_key{};
};

enum class LoadResult { Loaded, Missing, Error };
LoadResult LoadConfiguration(Configuration& value) noexcept;
bool ProtectConfiguration(const Configuration& value) noexcept;
bool RemoveConfiguration() noexcept;
bool ParsePublicKey(const wchar_t* hex, PublicKey& key) noexcept;
void FormatPublicKey(const PublicKey& key, wchar_t (&hex)[129]) noexcept;
}
