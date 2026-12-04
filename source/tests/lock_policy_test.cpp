#include "windows/service/lock_policy.h"

#include <cstdlib>
#include <iostream>
#include <string_view>

namespace {

void Check(bool condition, std::string_view message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}

}  // namespace

int main() {
    nearkey::LockPolicy policy;

    policy.ObserveLocked();
    Check(!policy.MayChallenge(true, false), "Startup into a locked session must not authorize a nearby phone");
    Check(!policy.MayChallenge(false, true), "An away phone must not authorize a challenge");
    Check(!policy.MayChallenge(true, false), "Startup into a locked session requires an unlocked baseline");

    policy.ObserveUnlocked(true);
    Check(!policy.MayChallenge(true, true), "An unlocked desktop must not start an unlock challenge");
    policy.ObserveLocked();
    Check(!policy.MayChallenge(true, false), "Win+L with a phone already nearby must stay locked");
    Check(!policy.MayChallenge(false, false), "Brief signal fading is not an observed departure");
    Check(!policy.MayChallenge(true, false), "A return from brief fading must stay locked");
    Check(!policy.MayChallenge(false, true), "An observed departure must wait for a return");
    Check(policy.MayChallenge(true, false), "A return after observed departure can start a challenge");

    policy.ObserveUnlocked(true);
    policy.ObserveLocked();
    Check(!policy.MayChallenge(true, false), "A previous departure cannot re-arm a new lock episode");
    policy.MayChallenge(false, true);
    policy.ObserveDisconnect();
    policy.ObserveLocked();
    Check(!policy.MayChallenge(true, false), "A disconnect must clear the previous authorization state");

    policy.ObserveUnlocked(true);
    policy.Reset();
    policy.ObserveLocked();
    policy.MayChallenge(false, true);
    Check(!policy.MayChallenge(true, false), "Reset must discard the previously trusted nearby baseline");

    std::cout << "Simulated service lock-policy cases passed\n";
}
