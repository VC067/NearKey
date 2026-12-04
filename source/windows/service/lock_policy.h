#pragma once

namespace nearkey {
class LockPolicy {
public:
    void ObserveUnlocked(bool is_near) noexcept {
        if (locked_) Reset();
        // A previously verified nearby phone establishes a baseline for this session.
        seen_near_ |= is_near;
    }

    void ObserveLocked() noexcept {
        locked_ = true;
        departure_seen_ = false;
    }

    void ObserveDisconnect() noexcept { Reset(); }

    bool MayChallenge(bool is_near, bool away) noexcept {
        if (!locked_ || !seen_near_) return false;
        departure_seen_ |= away;
        return departure_seen_ && is_near;
    }

    void Reset() noexcept { *this = {}; }

private:
    bool locked_ = false;
    bool seen_near_ = false;
    bool departure_seen_ = false;
};
}
