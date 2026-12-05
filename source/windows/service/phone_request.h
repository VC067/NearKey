#pragma once

#include <chrono>
#include <cstdint>

namespace nearkey {

class PhoneRequest {
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    enum class Phase { Idle, Waiting, Approving, Failed };

    Phase Status(uint32_t session, Time now) noexcept {
        if (session_ != session) return Phase::Idle;
        if ((phase_ == Phase::Waiting || phase_ == Phase::Approving) && now >= deadline_) {
            End(now, false);
        }
        return phase_;
    }

    bool Start(uint32_t session, Time now) noexcept {
        const auto phase = Status(session, now);
        if (phase == Phase::Waiting || phase == Phase::Approving || now < cooldown_until_) {
            return false;
        }
        ++id_;
        session_ = session;
        phase_ = Phase::Waiting;
        deadline_ = now + std::chrono::seconds(45);
        cooldown_until_ = now + kCooldown;
        return true;
    }

    bool Begin(uint32_t session, Time now) noexcept {
        if (Status(session, now) != Phase::Waiting) return false;
        phase_ = Phase::Approving;
        return true;
    }

    bool Approving(uint32_t session, uint64_t id, Time now) noexcept {
        return id_ == id && Status(session, now) == Phase::Approving;
    }

    void Finish(uint32_t session, uint64_t id, Time now, bool verified) noexcept {
        if (Approving(session, id, now)) End(now, verified);
    }

    void Cancel() noexcept {
        if (session_ == UINT32_MAX) return;
        ++id_;
        session_ = UINT32_MAX;
        phase_ = Phase::Idle;
        deadline_ = {};
    }

    uint64_t Id() const noexcept { return id_; }
    Time Deadline() const noexcept { return deadline_; }

private:
    void End(Time now, bool verified) noexcept {
        phase_ = verified ? Phase::Idle : Phase::Failed;
        deadline_ = {};
        cooldown_until_ = now + kCooldown;
    }

    static constexpr auto kCooldown = std::chrono::seconds(4);
    uint32_t session_ = UINT32_MAX;
    uint64_t id_ = 0;
    Phase phase_ = Phase::Idle;
    Time deadline_{};
    Time cooldown_until_{};
};

}
