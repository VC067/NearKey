#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>

namespace nearkey {

class UnlockGrant {
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;

    void Offer(uint32_t session, Time now) noexcept {
        session_ = session;
        expires_ = now + std::chrono::seconds(12);
        presence_ = now + std::chrono::milliseconds(500);
    }

    bool Available(uint32_t session, Time now) const noexcept {
        return session == session_ && now < Deadline();
    }

    void Observe(uint32_t session, Time now, bool present) noexcept {
        if (present && Available(session, now))
            presence_ = now + std::chrono::milliseconds(500);
        else
            Revoke();
    }

    Time Take(uint32_t session, Time now) noexcept {
        if (!Available(session, now)) return {};
        const auto until = Deadline();
        Revoke();
        return until;
    }

    void Revoke() noexcept { *this = {}; }

private:
    Time Deadline() const noexcept { return (std::min)(expires_, presence_); }
    uint32_t session_ = UINT32_MAX;
    Time expires_{};
    Time presence_{};
};

}
