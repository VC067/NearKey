#pragma once

#include <array>
#include <cstdint>

namespace nearkey {

using Nonce = std::array<std::uint8_t, 32>;
using Signature = std::array<std::uint8_t, 64>;
using PublicKey = std::array<std::uint8_t, 64>;
enum class ProofPurpose { PhoneInitiated, DesktopInitiated };

bool GenerateNonce(Nonce& nonce) noexcept;
bool ValidPublicKey(const PublicKey& key) noexcept;

// Verifies a P-256 response for this nonce using the enrolled phone's public key.
// The caller owns freshness, session scope, and single-use consumption.
bool VerifySignature(const PublicKey& key, const Nonce& nonce,
                     const Signature& signature,
                     ProofPurpose purpose = ProofPurpose::PhoneInitiated) noexcept;

}  // namespace nearkey
