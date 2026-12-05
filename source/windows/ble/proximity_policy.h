#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <optional>

namespace nearkey {

// RSSI varies with hardware, obstructions, orientation and transmit power. Treat
// this filter as a usability gate. Authentication is independent of RSSI.
class ProximityPolicy {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;

    static constexpr int kMinThreshold = -85;
    static constexpr int kDefaultThreshold = -55;
    static constexpr int kMaxThreshold = -35;

    explicit ProximityPolicy(int near_dbm = kDefaultThreshold)
        : near_dbm_(std::clamp(near_dbm, kMinThreshold, kMaxThreshold)) {}

    void Observe(int dbm, TimePoint now) {
        if (dbm < -126 || dbm >= 0) return;
        if (count_ != 0 && now - samples_[count_ - 1].time < kSampleSpacing) return;

        if (count_ != 0 && now - samples_[count_ - 1].time >= kLatestSampleAge) {
            away_ = Away(now);
            count_ = 0;
            weak_since_.reset();
        }

        if (count_ == samples_.size()) {
            samples_[0] = samples_[1];
            samples_[1] = samples_[2];
            --count_;
        }
        samples_[count_++] = {dbm, now};

        if (dbm >= near_dbm_ - kHysteresisDb) {
            weak_since_.reset();
        } else if (!weak_since_) {
            weak_since_ = now;
        } else if (was_near_) {
            const auto weak_for = now - *weak_since_;
            if (weak_for >= kDepartureTime && !departure_at_) departure_at_ = now;
            if (weak_for >= kWalkAwayTime) away_ = true;
        }
        if (Near(now)) {
            was_near_ = true;
            away_ = false;
            departure_at_.reset();
        }
    }

    bool Near(TimePoint now) const {
        if (count_ != samples_.size() || now < samples_[2].time ||
            now - samples_[2].time >= kLatestSampleAge ||
            now - samples_[0].time >= kSampleWindow || samples_[2].dbm < near_dbm_) {
            return false;
        }

        // The latest sample must itself qualify, and at least one older
        // sample must corroborate it (equivalent to the median of three).
        return samples_[0].dbm >= near_dbm_ || samples_[1].dbm >= near_dbm_;
    }

    bool NearSince(TimePoint now, TimePoint since) const {
        return Near(now) && samples_[0].time >= since;
    }

    bool Away(TimePoint now) const {
        return was_near_ && (away_ || (count_ != 0 &&
            now - samples_[count_ - 1].time >= kWalkAwayTime));
    }

    bool ObservedDeparture(TimePoint since = TimePoint::min()) const {
        return departure_at_ && *departure_at_ >= since;
    }

    void Reset() {
        count_ = 0;
        was_near_ = false;
        away_ = false;
        departure_at_.reset();
        weak_since_.reset();
    }

private:
    struct Sample {
        int dbm = 0;
        TimePoint time{};
    };

    static constexpr auto kSampleSpacing = std::chrono::milliseconds{90};
    static constexpr auto kSampleWindow = std::chrono::milliseconds{1200};
    static constexpr auto kLatestSampleAge = std::chrono::milliseconds{650};
    static constexpr auto kDepartureTime = std::chrono::milliseconds{1500};
    static constexpr auto kWalkAwayTime = std::chrono::seconds{4};
    static constexpr int kHysteresisDb = 8;

    int near_dbm_;
    std::array<Sample, 3> samples_{};
    std::size_t count_ = 0;
    bool was_near_ = false;
    bool away_ = false;
    std::optional<TimePoint> departure_at_;
    std::optional<TimePoint> weak_since_;
};

}  // namespace nearkey
