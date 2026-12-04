#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>

namespace nearkey {

class BleClient {
public:
    explicit BleClient(int near_dbm);
    ~BleClient();
    BleClient(const BleClient&) = delete;
    BleClient& operator=(const BleClient&) = delete;

    // Call all methods on the same initialized MTA thread. Internal watcher
    // callbacks can run concurrently and never use the owner's lifetime.
    bool Start() noexcept;
    void Stop() noexcept;
    void Reset() noexcept;
    bool IsHealthy() const noexcept;
    bool Near() const noexcept;
    bool AuthenticatedNear() const noexcept;
    bool Away() const noexcept;
    bool ObservedDeparture(std::chrono::steady_clock::time_point since) const noexcept;

    // Returns an untrusted candidate signature. The caller must verify it
    // against the enrolled key and challenge before calling MarkAuthenticated.
    std::optional<std::array<std::uint8_t, 64>> Exchange(
        const std::array<std::uint8_t, 32>& nonce,
        std::chrono::milliseconds timeout) noexcept;
    bool MarkAuthenticated() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace nearkey
