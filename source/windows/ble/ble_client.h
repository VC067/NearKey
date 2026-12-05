#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>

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
    bool Requestable() const noexcept;
    bool AuthenticatedNear(bool require_armed = false) const noexcept;
    bool Away() const noexcept;

    // Desktop requests discover only nearby peers advertising explicit
    // opt-in. All peers must advertise fresh armed presence after proof.
    enum class Initiator { Phone, Desktop };
    using CancelCheck = bool (*)(void*) noexcept;
    std::optional<std::array<std::uint8_t, 64>> Exchange(
        const std::array<std::uint8_t, 32>& nonce,
        std::chrono::milliseconds timeout,
        CancelCheck cancelled = nullptr, void* context = nullptr,
        Initiator initiator = Initiator::Phone,
        std::span<const std::uint8_t> recipient = {}) noexcept;
    bool MarkAuthenticated() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace nearkey
