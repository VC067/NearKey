#include "config.h"
#include "../common/handles.h"

#include <dpapi.h>
#include <sddl.h>

namespace nearkey {
namespace {
constexpr wchar_t kRegistryKey[] = L"SOFTWARE\\NearKey";
constexpr wchar_t kRegistryValue[] = L"Enrollment";
constexpr DWORD kMaxRecord = 8192;

int HexDigit(wchar_t c) noexcept {
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'a' && c <= L'f') return c - L'a' + 10;
    if (c >= L'A' && c <= L'F') return c - L'A' + 10;
    return -1;
}
}

bool ParsePublicKey(const wchar_t* hex, PublicKey& key) noexcept {
    for (size_t i = 0; i < key.size(); ++i) {
        const int high = HexDigit(hex[2 * i]);
        if (high < 0) return false;
        const int low = HexDigit(hex[2 * i + 1]);
        if (low < 0) return false;
        key[i] = static_cast<uint8_t>((high << 4) | low);
    }
    return hex[128] == L'\0' && ValidPublicKey(key);
}

void FormatPublicKey(const PublicKey& key, wchar_t (&hex)[129]) noexcept {
    constexpr wchar_t digits[] = L"0123456789abcdef";
    for (size_t i = 0; i < key.size(); ++i) {
        hex[2 * i] = digits[key[i] >> 4];
        hex[2 * i + 1] = digits[key[i] & 0x0f];
    }
    hex[128] = L'\0';
}

LoadResult LoadConfiguration(Configuration& value) noexcept {
    BYTE encrypted[kMaxRecord]{};
    DWORD encrypted_size = sizeof(encrypted);
    const auto status = RegGetValueW(HKEY_LOCAL_MACHINE, kRegistryKey, kRegistryValue,
        RRF_RT_REG_BINARY | RRF_SUBKEY_WOW6464KEY, nullptr, encrypted, &encrypted_size);
    if (status == ERROR_FILE_NOT_FOUND) return LoadResult::Missing;
    if (status != ERROR_SUCCESS) return LoadResult::Error;

    DATA_BLOB input{encrypted_size, encrypted};
    DATA_BLOB plaintext{};
    if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &plaintext)) return LoadResult::Error;
    const bool correct_size = plaintext.cbData == sizeof(value);
    if (correct_size) CopyMemory(&value, plaintext.pbData, sizeof(value));
    SecureZeroMemory(plaintext.pbData, plaintext.cbData);
    LocalFree(plaintext.pbData);
    if (!correct_size || value.version != kProtocolVersion || !IsTerminated(value.sid) ||
        !IsTerminated(value.account) || !IsTerminated(value.password) || !value.password[0] ||
        !value.sid[0] || !value.account[0] || value.near_dbm < -85 ||
        value.near_dbm > -35 || value.autolock > 1 || !ValidPublicKey(value.public_key)) {
        SecureZeroMemory(&value, sizeof(value));
        return LoadResult::Error;
    }
    return LoadResult::Loaded;
}

bool ProtectConfiguration(const Configuration& value) noexcept {
    DATA_BLOB input{sizeof(value), reinterpret_cast<BYTE*>(const_cast<Configuration*>(&value))};
    DATA_BLOB output{};
    if (!CryptProtectData(&input, L"NearKey enrollment", nullptr, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &output)) return false;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;;KA;;;SY)(A;;KA;;;BA)", SDDL_REVISION_1, &descriptor, nullptr)) {
        LocalFree(output.pbData);
        return false;
    }
    SECURITY_ATTRIBUTES attributes{sizeof(attributes), descriptor, FALSE};
    HKEY key{};
    bool success = false;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kRegistryKey, 0, nullptr, REG_OPTION_NON_VOLATILE,
                        KEY_SET_VALUE | WRITE_DAC | KEY_WOW64_64KEY, &attributes, &key, nullptr) ==
            ERROR_SUCCESS) {
        success = RegSetKeySecurity(key, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                   descriptor) == ERROR_SUCCESS &&
            RegSetValueExW(key, kRegistryValue, 0, REG_BINARY, output.pbData, output.cbData) ==
                ERROR_SUCCESS;
        RegCloseKey(key);
    }
    LocalFree(descriptor);
    LocalFree(output.pbData);
    return success;
}

bool RemoveConfiguration() noexcept {
    HKEY key{};
    const auto opened = RegOpenKeyExW(HKEY_LOCAL_MACHINE, kRegistryKey, 0,
                                      KEY_SET_VALUE | KEY_WOW64_64KEY, &key);
    if (opened == ERROR_FILE_NOT_FOUND) return true;
    if (opened != ERROR_SUCCESS) return false;
    const auto deleted = RegDeleteValueW(key, kRegistryValue);
    RegCloseKey(key);
    return deleted == ERROR_SUCCESS || deleted == ERROR_FILE_NOT_FOUND;
}
}
