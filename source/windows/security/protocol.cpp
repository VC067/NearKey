#include "protocol.h"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <string_view>

namespace nearkey {
namespace {

constexpr char kUnlockDomain[] = "NearKey unlock v1";
constexpr char kFingerprintDomain[] = "NearKey fingerprint v1";

struct AlgorithmDeleter {
    void operator()(void* handle) const noexcept {
        BCryptCloseAlgorithmProvider(handle, 0);
    }
};

struct KeyDeleter {
    void operator()(void* handle) const noexcept {
        BCryptDestroyKey(handle);
    }
};

using AlgorithmHandle = std::unique_ptr<void, AlgorithmDeleter>;
using KeyHandle = std::unique_ptr<void, KeyDeleter>;

AlgorithmHandle OpenAlgorithm(LPCWSTR algorithm) noexcept {
    BCRYPT_ALG_HANDLE handle = nullptr;
    if (BCryptOpenAlgorithmProvider(&handle, algorithm, MS_PRIMITIVE_PROVIDER, 0) != 0) {
        return {};
    }
    return AlgorithmHandle(handle);
}

KeyHandle ImportPublicKey(BCRYPT_ALG_HANDLE algorithm, const PublicKey& key) noexcept {
    if (algorithm == nullptr || std::all_of(key.begin(), key.end(), [](auto byte) { return byte == 0; })) {
        return {};
    }

    struct PublicKeyBlob {
        BCRYPT_ECCKEY_BLOB header;
        PublicKey coordinates;
    } blob{{BCRYPT_ECDSA_PUBLIC_P256_MAGIC, 32}, key};
    static_assert(sizeof(PublicKeyBlob) == sizeof(BCRYPT_ECCKEY_BLOB) + sizeof(PublicKey));

    BCRYPT_KEY_HANDLE handle = nullptr;
    if (BCryptImportKeyPair(algorithm, nullptr, BCRYPT_ECCPUBLIC_BLOB, &handle,
                            reinterpret_cast<PUCHAR>(&blob), sizeof(blob), 0) != 0) {
        return {};
    }
    return KeyHandle(handle);
}

}  // namespace

bool GenerateNonce(Nonce& nonce) noexcept {
    if (BCryptGenRandom(nullptr, nonce.data(), static_cast<ULONG>(nonce.size()),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0) {
        return true;
    }
    nonce.fill(0);
    return false;
}

bool ValidPublicKey(const PublicKey& key) noexcept {
    const auto algorithm = OpenAlgorithm(BCRYPT_ECDSA_P256_ALGORITHM);
    return static_cast<bool>(ImportPublicKey(algorithm.get(), key));
}

bool VerifySignature(const PublicKey& key, const Nonce& nonce,
                     const Signature& signature, ProofPurpose purpose) noexcept {
    const auto algorithm = OpenAlgorithm(BCRYPT_ECDSA_P256_ALGORITHM);
    const auto publicKey = ImportPublicKey(algorithm.get(), key);
    const auto sha256 = OpenAlgorithm(BCRYPT_SHA256_ALGORITHM);
    if (!publicKey || !sha256) {
        return false;
    }

    // sizeof includes the single domain separator NUL on the wire.
    const auto domain = purpose == ProofPurpose::DesktopInitiated
        ? std::string_view{kFingerprintDomain, sizeof(kFingerprintDomain)}
        : std::string_view{kUnlockDomain, sizeof(kUnlockDomain)};
    std::array<UCHAR, sizeof(kFingerprintDomain) + Nonce{}.size()> message{};
    std::memcpy(message.data(), domain.data(), domain.size());
    std::memcpy(message.data() + domain.size(), nonce.data(), nonce.size());

    std::array<UCHAR, 32> digest{};
    if (BCryptHash(sha256.get(), nullptr, 0, message.data(),
                   static_cast<ULONG>(domain.size() + nonce.size()),
                   digest.data(), static_cast<ULONG>(digest.size())) != 0) {
        return false;
    }

    auto signatureBytes = signature;
    return BCryptVerifySignature(publicKey.get(), nullptr, digest.data(),
                                 static_cast<ULONG>(digest.size()), signatureBytes.data(),
                                 static_cast<ULONG>(signatureBytes.size()), 0) == 0;
}

}  // namespace nearkey
