#include "windows/service/unlock_grant.h"

#include <cstdlib>
#include <iostream>

namespace {
using namespace std::chrono_literals;
using Grant = nearkey::UnlockGrant;

void Check(bool passed, const char* message) {
    if (!passed) {
        std::cerr << message << '\n';
        std::exit(EXIT_FAILURE);
    }
}
}

int main() {
    const auto now = Grant::Time{} + 30s;
    Grant grant;

    Check(!grant.Available(2, now), "A fresh lock or wake has no approval");
    grant.Offer(2, now);
    Check(!grant.Available(3, now), "Approval belongs to the exact session");
    grant.Observe(2, now + 250ms, true);
    Check(grant.Take(2, now + 400ms) == now + 750ms, "A nearby phone approves one sign-in");
    Check(grant.Take(2, now + 400ms) == Grant::Time{}, "A grant cannot be consumed twice");

    grant.Offer(2, now);
    grant.Revoke();
    Check(!grant.Available(2, now), "Suspend or an account change revokes prior approval");

    grant.Offer(2, now);
    grant.Observe(2, now + 200ms, false);
    grant.Observe(2, now + 300ms, true);
    Check(!grant.Available(2, now + 300ms), "Returning cannot revive an old approval");

    grant.Offer(2, now);
    grant.Observe(2, now + 600ms, true);
    Check(!grant.Available(2, now + 600ms), "A stale presence window cannot be extended");

    grant.Offer(2, now);
    for (auto elapsed = 250ms; elapsed < 12s; elapsed += 250ms)
        grant.Observe(2, now + elapsed, true);
    Check(!grant.Available(2, now + 12s), "Continuous presence cannot extend approval indefinitely");
}
