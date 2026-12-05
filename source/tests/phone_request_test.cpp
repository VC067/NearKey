#include "windows/service/phone_request.h"

#include <cstdlib>
#include <iostream>

namespace {

using namespace std::chrono_literals;
using nearkey::PhoneRequest;
using Phase = PhoneRequest::Phase;

constexpr auto start = PhoneRequest::Clock::time_point{} + 1min;
constexpr uint32_t session = 9;

void Check(bool condition, const char* message) {
    if (condition) return;
    std::cerr << message << '\n';
    std::exit(EXIT_FAILURE);
}

void CheckRequestScope() {
    PhoneRequest request;
    Check(request.Status(session, start) == Phase::Idle, "No request is pending on startup");
    Check(!request.Begin(session, start), "A request must exist before Bluetooth starts");
    Check(request.Start(session, start), "A new request is accepted for the locked session");
    const auto id = request.Id();
    Check(request.Status(session, start) == Phase::Waiting, "A new request waits for a phone");
    Check(request.Deadline() == start + 45s, "A request expires without phone approval");
    Check(!request.Start(session, start + 6s), "Repeated clicks cannot replace a pending request");
    Check(request.Id() == id && request.Deadline() == start + 45s,
          "Repeated clicks cannot extend the pending deadline");

    Check(!request.Begin(session + 1, start + 6s), "Another session cannot start the exchange");
    Check(request.Begin(session, start + 6s), "The locked session can begin its exchange");
    Check(request.Status(session, start + 6s) == Phase::Approving, "A begun request awaits approval");
    Check(!request.Begin(session, start + 7s), "One request starts at most one exchange");
    Check(request.Approving(session, id, start + 7s), "The current request accepts its pending exchange");
    Check(!request.Approving(session + 1, id, start + 7s), "A pending exchange cannot authorize another session");
    Check(!request.Approving(session, id + 1, start + 7s), "A result must match the request identifier");
    request.Finish(session + 1, id, start + 7s, true);
    request.Finish(session, id + 1, start + 7s, true);
    Check(request.Approving(session, id, start + 7s), "Unrelated completions cannot end the current exchange");
    request.Finish(session, id, start + 8s, true);
    Check(!request.Approving(session, id, start + 8s), "A successful exchange cannot complete twice");
}

void CheckCancellationAndRetry() {
    PhoneRequest request;
    Check(request.Start(session, start), "Start a request for cancellation");
    const auto old_id = request.Id();
    Check(request.Begin(session, start), "Begin the request before cancellation");
    request.Cancel();
    Check(!request.Approving(session, old_id, start), "Cancellation invalidates a pending exchange");
    Check(!request.Start(session, start + 3999ms), "Cancellation must preserve the request throttle");
    Check(request.Start(session, start + 4s), "A new request can start after the throttle");
    const auto id = request.Id();
    Check(id != old_id && request.Begin(session, start + 4s), "A retry uses a new request identifier");
    request.Finish(session, old_id, start + 5s, true);
    Check(request.Approving(session, id, start + 5s), "A cancelled request cannot complete a newer request");
    request.Finish(session, id, start + 5s, false);
    Check(request.Status(session, start + 5s) == Phase::Failed, "A rejected exchange reports failure");
    Check(!request.Approving(session, id, start + 5s), "A rejected exchange cannot authorize unlock");
    Check(!request.Start(session, start + 8999ms), "Failure throttles immediate retries");
    Check(request.Start(session, start + 9s), "A rejected request can be retried after the cooldown");
}

void CheckDeadline() {
    PhoneRequest waiting;
    Check(waiting.Start(session, start), "Start a request that never reaches a phone");
    Check(!waiting.Begin(session, start + 45s), "An expired request cannot start an exchange");

    PhoneRequest approving;
    Check(approving.Start(session, start) && approving.Begin(session, start),
          "Start an exchange before the deadline");
    const auto id = approving.Id();
    Check(approving.Approving(session, id, start + 44999ms), "Approval remains valid before expiry");
    Check(!approving.Approving(session, id, start + 45s), "An approval expires at the deadline");
    approving.Finish(session, id, start + 46s, true);
    Check(!approving.Approving(session, id, start + 46s), "A late completion cannot revive the request");
}

}  // namespace

int main() {
    CheckRequestScope();
    CheckCancellationAndRetry();
    CheckDeadline();
    std::cout << "Simulated phone request cases passed\n";
}
