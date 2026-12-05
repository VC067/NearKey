#include "windows/security/protocol.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string_view>

namespace {

using namespace nearkey;

constexpr std::uint8_t HexDigit(char digit) {
    return static_cast<std::uint8_t>(digit <= '9' ? digit - '0' : digit - 'a' + 10);
}

template <std::size_t N>
constexpr auto FromHex(const char (&text)[N]) {
    static_assert(N % 2 == 1);
    std::array<std::uint8_t, (N - 1) / 2> result{};
    for (std::size_t index = 0; index < result.size(); ++index) {
        const auto high = HexDigit(text[2 * index]);
        const auto low = HexDigit(text[2 * index + 1]);
        result[index] = static_cast<std::uint8_t>((high << 4) | low);
    }
    return result;
}

void Check(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

constexpr PublicKey public_key = FromHex(
    "91b184c90b06a4bb55ba0dd4b20a070b49e3639583dbf5ae0b01bfabcc1d3ffd6c9"
    "4538d13bf538d5504a76273f836dec80118a0d09589390bd50eec44623234");

constexpr Nonce nonce = FromHex(
    "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");

constexpr Signature signature = FromHex(
    "d793808cd7c02a78d2646abcf766cfb0f148335aeefa31d89397867458d279c300"
    "bc354a7389c07e9dddb35fddce79e04a2fb525762a86920c89531028f07bed");

// The P-256 generator is a valid public key distinct from the fixture signer.
constexpr PublicKey other_key = FromHex(
    "6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296"
    "4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5");

// OpenSSL test vectors use the same public key and nonce for both purposes.
constexpr Signature phone_signature = FromHex(
    "105c18fb0178ee6e821c8ebcaed3f136e60607775301984e135db4d839b5cd2c"
    "1e54b1a905fe632e694851b3c9948d79b970eaa576d1087823cd29c5c6306fdb");
constexpr Signature fingerprint_signature = FromHex(
    "c1bc83c62579921b7a6f7ad58b36524aa26e473c58d7fdab6f8c3bf24459eff0"
    "1f0f686cbea29a9ccff5d8cf89c864566d0845dc54197d42646405835f6e2eee");

}  // namespace

int main() {
    Check(ValidPublicKey(public_key), "Fixture public key should be accepted");
    Check(ValidPublicKey(other_key), "Second valid curve point should be accepted");
    Check(!ValidPublicKey(PublicKey{}), "Zero coordinates are not a valid public key");
    Check(VerifySignature(public_key, nonce, signature), "Fixture signature should verify");
    Check(!VerifySignature(other_key, nonce, signature), "A signature from the unpinned key must fail");
    Check(VerifySignature(other_key, nonce, phone_signature, ProofPurpose::PhoneInitiated),
          "Phone-initiated proof should verify in its own purpose");
    Check(VerifySignature(other_key, nonce, fingerprint_signature, ProofPurpose::DesktopInitiated),
          "Desktop fingerprint proof should verify in its own purpose");
    Check(!VerifySignature(other_key, nonce, phone_signature, ProofPurpose::DesktopInitiated),
          "Phone-initiated proof must fail in the desktop fingerprint flow");
    Check(!VerifySignature(other_key, nonce, fingerprint_signature, ProofPurpose::PhoneInitiated),
          "Desktop fingerprint proof must fail in the phone-initiated flow");
    Check(!VerifySignature(public_key, nonce, fingerprint_signature, ProofPurpose::DesktopInitiated),
          "Desktop fingerprint proof must match the enrolled phone key");

    auto different_nonce = nonce;
    different_nonce.back() ^= 1;
    Check(!VerifySignature(public_key, different_nonce, signature),
          "A signature for a previous challenge must fail against a different nonce");
    Check(!VerifySignature(other_key, different_nonce, fingerprint_signature,
                           ProofPurpose::DesktopInitiated),
          "A desktop fingerprint proof must fail against a different nonce");

    auto malformed_signature = signature;
    malformed_signature.front() ^= 1;
    Check(!VerifySignature(public_key, nonce, malformed_signature), "Altered signatures must fail");
    Check(!VerifySignature(public_key, nonce, Signature{}), "Zero signature must fail");

    Nonce first{};
    Nonce second{};
    Check(GenerateNonce(first) && GenerateNonce(second), "CNG should generate both challenges");
    Check(first != second, "Successive challenges should be different");
    std::cout << "Windows CNG protocol cases passed\n";
}
