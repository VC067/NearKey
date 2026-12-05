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
    bool Ready() const noexcept;
    bool AuthenticatedNear(bool require_armed = false) const noexcept;
    bool Away() const noexcept;

    // An armed nearby peer must return a signature and provide fresh proximity
    // observations. The caller must verify the signature before marking it.
    using CancelCheck = bool (*)(void*) noexcept;
    std::optional<std::array<std::uint8_t, 64>> Exchange(
        const std::array<std::uint8_t, 32>& nonce,
        std::chrono::milliseconds timeout,
        CancelCheck cancelled = nullptr, void* context = nullptr) noexcept;
    bool MarkAuthenticated() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace nearkey
