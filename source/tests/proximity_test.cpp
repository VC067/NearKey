#include "windows/ble/proximity_policy.h"

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string_view>

namespace {

using nearkey::ProximityPolicy;
using namespace std::chrono_literals;

void Check(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

constexpr auto start = ProximityPolicy::TimePoint{} + 10s;

void ObserveApproach(ProximityPolicy& policy, int rssi) {
    policy.Observe(rssi, start);
    policy.Observe(rssi, start + 100ms);
    policy.Observe(rssi, start + 220ms);
}

}  // namespace

int main() {
    ProximityPolicy empty;
    Check(!empty.Near(start), "An unseen phone must not be near");
    Check(!empty.Away(start), "Missing evidence at startup must not establish departure");

    ProximityPolicy single_spike;
    single_spike.Observe(-80, start);
    single_spike.Observe(-80, start + 100ms);
    single_spike.Observe(-40, start + 220ms);
    Check(!single_spike.Near(start + 220ms), "A single strong packet cannot establish proximity");

    ProximityPolicy short_burst;
    short_burst.Observe(-45, start);
    short_burst.Observe(-45, start + 10ms);
    short_burst.Observe(-45, start + 20ms);
    Check(!short_burst.Near(start + 20ms), "Packets with insufficient temporal spread must not unlock");

    ProximityPolicy nearby;
    ObserveApproach(nearby, -45);
    Check(nearby.Near(start + 220ms), "Stable near samples should establish proximity");
    Check(!nearby.NearSince(start + 220ms, start + 110ms),
          "Pre-approval samples cannot satisfy the post-proof check");
    ProximityPolicy fresh_after_proof = nearby;
    fresh_after_proof.Observe(-45, start + 360ms);
    fresh_after_proof.Observe(-45, start + 480ms);
    Check(!fresh_after_proof.NearSince(start + 480ms, start + 230ms),
          "The post-proof check requires three fresh samples");
    fresh_after_proof.Observe(-45, start + 600ms);
    Check(fresh_after_proof.NearSince(start + 600ms, start + 230ms),
          "A fresh qualifying signal window allows a verified proof to proceed");
    Check(!nearby.Away(start + 220ms), "Near and away must not overlap");
    nearby.Observe(-59, start + 420ms);
    Check(!nearby.Away(start + 420ms), "A marginal sample must not establish departure");
    Check(!nearby.Near(start + 5s), "Stale samples must not authorize unlock");
    Check(nearby.Away(start + 5s), "Sustained loss should establish departure after proximity");
    Check(!nearby.ObservedDeparture(), "Signal loss alone must not establish an observed departure");

    ProximityPolicy departure;
    ObserveApproach(departure, -45);
    for (auto elapsed = 400ms; elapsed <= 1800ms; elapsed += 200ms) {
        departure.Observe(-70, start + elapsed);
    }
    Check(!departure.ObservedDeparture(), "A short weak-signal period cannot re-arm manual lock");
    departure.Observe(-70, start + 2s);
    Check(departure.ObservedDeparture(), "Sustained weak samples should establish observed departure");
    Check(departure.ObservedDeparture(start + 1900ms), "A departure after locking can re-arm");
    Check(!departure.ObservedDeparture(start + 2100ms), "A departure before locking cannot re-arm");
    Check(!departure.Away(start + 2s), "Walk-away lock requires a longer dwell");
    for (auto elapsed = 2200ms; elapsed <= 4400ms; elapsed += 200ms) {
        departure.Observe(-70, start + elapsed);
    }
    Check(departure.Away(start + 4400ms), "Sustained weak samples should allow walk-away lock");
    departure.Observe(-45, start + 4600ms);
    departure.Observe(-45, start + 4800ms);
    Check(departure.Near(start + 4800ms), "Near evidence must recover after returning");
    Check(!departure.Away(start + 4800ms), "A return must clear walk-away status");
    Check(!departure.ObservedDeparture(), "A return must clear observed departure");

    ProximityPolicy invalid;
    invalid.Observe(127, start);
    invalid.Observe(-45, start + 100ms);
    invalid.Observe(-45, start + 220ms);
    Check(!invalid.Near(start + 220ms), "Invalid or unknown RSSI must not count as a sample");

    ProximityPolicy stricter(-50);
    ProximityPolicy more_sensitive(-65);
    ObserveApproach(stricter, -60);
    ObserveApproach(more_sensitive, -60);
    Check(!stricter.Near(start + 220ms), "A stricter threshold should reject the same weak signal");
    Check(more_sensitive.Near(start + 220ms), "An adjusted threshold should affect near decisions");
    more_sensitive.Reset();
    Check(!more_sensitive.Near(start + 220ms), "Reset must discard prior samples");
    Check(!more_sensitive.Away(start + 5s), "Reset must discard prior departure evidence");
    std::cout << "Simulated proximity cases passed\n";
}
