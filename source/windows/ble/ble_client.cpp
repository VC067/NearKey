#include "ble_client.h"
#include "proximity_policy.h"

#include <windows.h>
#include <winrt/Windows.Devices.Bluetooth.Advertisement.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <mutex>
#include <thread>

namespace nearkey {
namespace {
using namespace std::chrono_literals;
using namespace winrt::Windows::Devices::Bluetooth;
using namespace winrt::Windows::Devices::Bluetooth::Advertisement;
using namespace winrt::Windows::Devices::Bluetooth::GenericAttributeProfile;
using namespace winrt::Windows::Storage::Streams;
using winrt::Windows::Foundation::AsyncStatus;
using Clock = ProximityPolicy::Clock;

constexpr winrt::guid kService{0x96e66a00, 0x3e54, 0x46cb,
    {0xb5, 0xf4, 0xa7, 0xc4, 0x1d, 0x78, 0xae, 0x21}};
constexpr winrt::guid kChallenge{0x96e66a01, 0x3e54, 0x46cb,
    {0xb5, 0xf4, 0xa7, 0xc4, 0x1d, 0x78, 0xae, 0x21}};
constexpr winrt::guid kSignature{0x96e66a02, 0x3e54, 0x46cb,
    {0xb5, 0xf4, 0xa7, 0xc4, 0x1d, 0x78, 0xae, 0x21}};
constexpr winrt::guid kArmed{0x96e66a04, 0x3e54, 0x46cb,
    {0xb5, 0xf4, 0xa7, 0xc4, 0x1d, 0x78, 0xae, 0x21}};
constexpr winrt::guid kRequestable{0x96e66a05, 0x3e54, 0x46cb,
    {0xb5, 0xf4, 0xa7, 0xc4, 0x1d, 0x78, 0xae, 0x21}};
constexpr std::uint8_t kPendingApproval = 0x80;
constexpr std::uint8_t kRecipientFrame = 4;
constexpr std::size_t kFramePayloadSize = 16;
constexpr std::size_t kCandidateCapacity = 8;

enum class AdvertisementMode { Idle, Armed, Requestable };

struct Address {
    std::uint64_t value;
    BluetoothAddressType type;

    bool operator==(const Address&) const = default;
};

struct Candidate {
    Address address;
    ProximityPolicy proximity;
    Clock::time_point seen;
    std::optional<Clock::time_point> last_attempt;
    int dbm;
    AdvertisementMode mode;
    Clock::time_point mode_since;

    bool Ready(AdvertisementMode expected, Clock::time_point now) const noexcept {
        return mode == expected &&
            (expected == AdvertisementMode::Requestable ?
                proximity.NearSince(now, mode_since) : proximity.Near(now));
    }
};

struct ScanState {
    explicit ScanState(int threshold) : near_dbm(threshold) {}

    Candidate* Find(Address address) {
        for (auto& slot : candidates) {
            if (slot && slot->address == address) return &*slot;
        }
        return nullptr;
    }

    Candidate* Authenticated() {
        return authenticated ? Find(*authenticated) : nullptr;
    }

    Candidate* NextCandidate(AdvertisementMode mode, Clock::time_point now,
                             std::span<const Address> ignored = {}) {
        Candidate* best = nullptr;
        for (auto& slot : candidates) {
            if (!slot || !slot->Ready(mode, now) ||
                std::find(ignored.begin(), ignored.end(), slot->address) != ignored.end() ||
                (slot->last_attempt && now - *slot->last_attempt < 800ms)) {
                continue;
            }
            if (slot->address == authenticated) return &*slot;
            if (!best || slot->dbm > best->dbm) best = &*slot;
        }
        return best;
    }

    void Observe(Address address, int dbm, AdvertisementMode mode, Clock::time_point seen) {
        std::lock_guard lock(mutex);
        if (seen < ignore_before) return;

        if (auto* candidate = Find(address)) {
            if (seen <= candidate->seen) return;
            candidate->seen = seen;
            candidate->dbm = dbm;
            if (candidate->mode != mode) {
                candidate->mode = mode;
                candidate->mode_since = seen;
            }
            candidate->proximity.Observe(dbm, seen);
            return;
        }

        // Keep memory bounded and reserve the authenticated address for
        // walk-away tracking even when other devices become visible.
        std::optional<Candidate>* free_slot = nullptr;
        for (auto& slot : candidates) {
            if (!slot) {
                free_slot = &slot;
                break;
            }
            if (slot->address != authenticated &&
                (!free_slot || slot->seen < (*free_slot)->seen)) {
                free_slot = &slot;
            }
        }
        if (!free_slot) return;
        auto& candidate = free_slot->emplace(Candidate{
            address, ProximityPolicy(near_dbm), seen, std::nullopt, dbm, mode, seen});
        candidate.proximity.Observe(dbm, seen);
    }

    void Reset() {
        std::lock_guard lock(mutex);
        candidates = {};
        authenticated.reset();
        ignore_before = Clock::now();
    }

    const int near_dbm;
    std::mutex mutex;
    std::array<std::optional<Candidate>, kCandidateCapacity> candidates;
    std::optional<Address> authenticated;
    Clock::time_point ignore_before = Clock::now();
};

void ReceiveAdvertisement(const std::weak_ptr<ScanState>& destination,
                          const BluetoothLEAdvertisementReceivedEventArgs& event) noexcept {
    try {
        const auto scan = destination.lock();
        if (!scan || !event.IsConnectable() || event.IsAnonymous()) return;

        const auto uuids = event.Advertisement().ServiceUuids();
        const bool armed = std::find(uuids.begin(), uuids.end(), kArmed) != uuids.end();
        const bool requestable = std::find(uuids.begin(), uuids.end(), kRequestable) != uuids.end();
        if (armed && requestable) return;
        if (!armed && !requestable &&
            std::find(uuids.begin(), uuids.end(), kService) == uuids.end()) return;
        const auto mode = armed ? AdvertisementMode::Armed :
            requestable ? AdvertisementMode::Requestable : AdvertisementMode::Idle;

        // Use the reading's timestamp so an advertisement queued across
        // Modern Standby cannot count as a new radio observation on resume.
        const auto age = winrt::clock::now() - event.Timestamp();
        if (age < 0ms || age > 500ms) return;

        const int dbm = event.RawSignalStrengthInDBm();
        if (dbm < -126 || dbm >= 0) return;

        const auto observed = Clock::now() - std::chrono::duration_cast<Clock::duration>(age);
        scan->Observe({event.BluetoothAddress(), event.BluetoothAddressType()}, dbm, mode, observed);
    } catch (...) {
        // An invalid or revoked event never contributes to proximity.
    }
}

struct ExchangeWindow {
    Clock::time_point deadline;
    BleClient::CancelCheck cancelled;
    void* context;

    bool IsOpen() const noexcept {
        return Clock::now() < deadline && (!cancelled || !cancelled(context));
    }
};

template <typename T>
std::optional<T> WaitUntil(const winrt::Windows::Foundation::IAsyncOperation<T>& operation,
                           const ExchangeWindow& window,
                           std::chrono::milliseconds maximum_wait) {
    const auto deadline = std::min(window.deadline, Clock::now() + maximum_wait);
    auto completed = std::make_shared<winrt::handle>(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!completed->get()) winrt::throw_last_error();
    operation.Completed([completed](const auto&, AsyncStatus) { SetEvent(completed->get()); });

    while (window.IsOpen()) {
        const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
        if (remaining <= 0ms) break;
        const auto wait_ms = static_cast<DWORD>(std::min(remaining, 125ms).count());
        const auto result = WaitForSingleObject(completed->get(), wait_ms);
        if (result == WAIT_OBJECT_0) {
            if (Clock::now() >= deadline || !window.IsOpen()) return std::nullopt;
            return operation.GetResults();
        }
        if (result != WAIT_TIMEOUT) break;
    }
    // Windows may still take time to release or disconnect the radio. This
    // request cannot supply a result after cancellation or the deadline.
    operation.Cancel();
    return std::nullopt;
}

GattDeviceService FindService(const BluetoothLEDevice& device, const ExchangeWindow& window) {
    const auto cached = WaitUntil(
        device.GetGattServicesForUuidAsync(kService, BluetoothCacheMode::Cached), window, 4s);
    if (cached && cached->Status() == GattCommunicationStatus::Success &&
        cached->Services().Size() == 1) {
        return cached->Services().GetAt(0);
    }
    if (!window.IsOpen()) return nullptr;

    const auto discovered = WaitUntil(
        device.GetGattServicesForUuidAsync(kService, BluetoothCacheMode::Uncached), window, 5s);
    if (!discovered || discovered->Status() != GattCommunicationStatus::Success ||
        discovered->Services().Size() != 1) {
        return nullptr;
    }
    return discovered->Services().GetAt(0);
}

std::optional<std::array<std::uint8_t, 64>> GattExchange(
    Address address, const std::array<std::uint8_t, 32>& nonce, const ExchangeWindow& window,
    std::span<const std::uint8_t> recipient, bool& recipient_accepted) {
    if (!window.IsOpen()) return std::nullopt;
    const auto device = WaitUntil(
        BluetoothLEDevice::FromBluetoothAddressAsync(address.value, address.type), window, 4s);
    if (!device || !*device || !device->DeviceInformation().Pairing().IsPaired()) {
        return std::nullopt;
    }

    const auto service = FindService(*device, window);
    if (!service || !window.IsOpen()) return std::nullopt;
    const auto list = WaitUntil(service.GetCharacteristicsAsync(BluetoothCacheMode::Cached),
                                window, 4s);
    if (!list || list->Status() != GattCommunicationStatus::Success) return std::nullopt;

    GattCharacteristic challenge{nullptr};
    GattCharacteristic response{nullptr};
    for (const auto& attribute : list->Characteristics()) {
        if (attribute.Uuid() == kChallenge) {
            if (challenge) return std::nullopt;
            challenge = attribute;
        } else if (attribute.Uuid() == kSignature) {
            if (response) return std::nullopt;
            response = attribute;
        }
    }
    if (!challenge || !response) return std::nullopt;
    challenge.ProtectionLevel(GattProtectionLevel::EncryptionRequired);
    response.ProtectionLevel(GattProtectionLevel::EncryptionRequired);

    // Each 17-byte write fits a default 23-byte ATT MTU. Windows requests a
    // long attribute read for the 64-byte result when the negotiated MTU is small.
    const auto write_frame = [&](std::uint8_t index, std::span<const std::uint8_t> payload) {
        if (!window.IsOpen()) return false;
        std::array<std::uint8_t, 1 + kFramePayloadSize> frame{};
        frame[0] = index;
        std::copy(payload.begin(), payload.end(), frame.begin() + 1);
        DataWriter writer;
        writer.WriteBytes(frame);
        const auto result = WaitUntil(challenge.WriteValueAsync(
            writer.DetachBuffer(), GattWriteOption::WriteWithResponse), window, 3s);
        return result && *result == GattCommunicationStatus::Success;
    };
    const std::uint8_t first_index = recipient.empty() ? 0 : 2;
    if (!recipient.empty()) {
        if (!write_frame(kRecipientFrame, recipient)) return std::nullopt;
        recipient_accepted = true;
    }
    for (std::uint8_t index = 0; index < 2; ++index) {
        const auto part = std::span(nonce).subspan(index * kFramePayloadSize, kFramePayloadSize);
        if (!write_frame(static_cast<std::uint8_t>(first_index + index), part)) return std::nullopt;
    }

    while (window.IsOpen()) {
        const auto result = WaitUntil(response.ReadValueAsync(BluetoothCacheMode::Uncached),
                                      window, 3s);
        if (!result) return std::nullopt;
        const auto status = result->Status();
        if (status == GattCommunicationStatus::Success) {
            std::array<std::uint8_t, 64> signature{};
            const auto buffer = result->Value();
            if (!buffer || buffer.Length() != signature.size()) return std::nullopt;
            DataReader::FromBuffer(buffer).ReadBytes(signature);
            service.Close();
            device->Close();
            return signature;
        }
        const auto error = result->ProtocolError();
        if (status != GattCommunicationStatus::ProtocolError || !error ||
            error.Value() != kPendingApproval) {
            return std::nullopt;
        }
        std::this_thread::sleep_for(200ms);
    }
    return std::nullopt;
}
}  // namespace

struct BleClient::Impl {
    explicit Impl(int threshold) : near_dbm(threshold) {}

    const int near_dbm;
    std::shared_ptr<ScanState> scan;
    BluetoothLEAdvertisementWatcher watcher{nullptr};
    BluetoothLEAdvertisementWatcher::Received_revoker received;
    std::optional<Address> last_response;
};

BleClient::BleClient(int near_dbm) : impl_(std::make_unique<Impl>(near_dbm)) {}

BleClient::~BleClient() { Stop(); }

bool BleClient::Start() noexcept {
    if (IsHealthy()) return true;
    Stop();
    try {
        impl_->scan = std::make_shared<ScanState>(impl_->near_dbm);
        impl_->watcher = BluetoothLEAdvertisementWatcher();
        impl_->watcher.ScanningMode(BluetoothLEScanningMode::Passive);
        impl_->received = impl_->watcher.Received(winrt::auto_revoke,
            [destination = std::weak_ptr<ScanState>(impl_->scan)](const auto&, const auto& event) {
                ReceiveAdvertisement(destination, event);
            });
        impl_->watcher.Start();
        return IsHealthy();
    } catch (...) {
        Stop();
        return false;
    }
}

void BleClient::Stop() noexcept {
    impl_->last_response.reset();
    impl_->scan.reset();
    impl_->received.revoke();
    if (impl_->watcher) {
        try {
            impl_->watcher.Stop();
        } catch (...) {
            // A removed adapter may already have stopped the watcher.
        }
        impl_->watcher = nullptr;
    }
}

void BleClient::Reset() noexcept {
    impl_->last_response.reset();
    if (impl_->scan) impl_->scan->Reset();
}

bool BleClient::IsHealthy() const noexcept {
    try {
        return impl_->watcher && impl_->watcher.Status() ==
            BluetoothLEAdvertisementWatcherStatus::Started;
    } catch (...) {
        return false;
    }
}

bool BleClient::Ready() const noexcept {
    if (!IsHealthy()) return false;
    std::lock_guard lock(impl_->scan->mutex);
    return impl_->scan->NextCandidate(AdvertisementMode::Armed, Clock::now()) != nullptr;
}

bool BleClient::Requestable() const noexcept {
    if (!IsHealthy()) return false;
    std::lock_guard lock(impl_->scan->mutex);
    return impl_->scan->NextCandidate(AdvertisementMode::Requestable, Clock::now()) != nullptr;
}

bool BleClient::AuthenticatedNear(bool require_armed) const noexcept {
    if (!IsHealthy()) return false;
    std::lock_guard lock(impl_->scan->mutex);
    const auto* candidate = impl_->scan->Authenticated();
    return candidate && (!require_armed || candidate->mode == AdvertisementMode::Armed) &&
        candidate->proximity.Near(Clock::now());
}

bool BleClient::Away() const noexcept {
    if (!IsHealthy()) return false;
    std::lock_guard lock(impl_->scan->mutex);
    const auto* candidate = impl_->scan->Authenticated();
    return candidate && candidate->proximity.Away(Clock::now());
}

std::optional<std::array<std::uint8_t, 64>> BleClient::Exchange(
    const std::array<std::uint8_t, 32>& nonce, std::chrono::milliseconds timeout,
    CancelCheck cancelled, void* context, Initiator initiator,
    std::span<const std::uint8_t> recipient) noexcept {
    impl_->last_response.reset();
    if (!IsHealthy() || timeout <= 0ms) return std::nullopt;
    const bool desktop = initiator == Initiator::Desktop;
    if (desktop ? recipient.size() != kFramePayloadSize : !recipient.empty()) return std::nullopt;
    try {
        const ExchangeWindow window{Clock::now() + timeout, cancelled, context};
        const auto mode = desktop ? AdvertisementMode::Requestable : AdvertisementMode::Armed;
        std::array<Address, kCandidateCapacity> ignored{};
        std::size_t attempted = 0;
        Address address{};
        std::optional<std::array<std::uint8_t, 64>> signature;
        while (window.IsOpen() && IsHealthy() && attempted < ignored.size()) {
            bool found = false;
            {
                const auto now = Clock::now();
                std::lock_guard lock(impl_->scan->mutex);
                auto* candidate = impl_->scan->NextCandidate(mode, now,
                    std::span(ignored).first(attempted));
                if (candidate) {
                    address = candidate->address;
                    candidate->last_attempt = now;
                    found = true;
                }
            }
            if (!found) {
                if (!desktop) break;
                std::this_thread::sleep_for(125ms);
                continue;
            }

            ignored[attempted++] = address;
            bool recipient_accepted = false;
            try {
                signature = GattExchange(address, nonce, window, recipient, recipient_accepted);
            } catch (...) {
                // Continue with another candidate only before an opt-in phone
                // has acknowledged its recipient frame.
            }
            if (signature || !desktop || recipient_accepted) break;
        }
        if (!signature) return std::nullopt;

        // The phone may pause advertising during GATT. Require a new sample
        // window after proof and an armed advertisement after the connection.
        const auto read_at = Clock::now();
        const auto rescan_until = std::min(window.deadline, read_at + 1500ms);
        while (Clock::now() < rescan_until && window.IsOpen() && IsHealthy()) {
            {
                std::lock_guard lock(impl_->scan->mutex);
                const auto* candidate = impl_->scan->Find(address);
                if (candidate && candidate->mode == AdvertisementMode::Armed &&
                    candidate->proximity.NearSince(Clock::now(),
                        std::max(read_at, candidate->mode_since))) {
                    impl_->last_response = address;
                    return signature;
                }
            }
            std::this_thread::sleep_for(40ms);
        }
        return std::nullopt;
    } catch (...) {
        // Missing radio access, expired requests and malformed attribute values
        // leave Windows locked. The next attempt always gets a fresh challenge.
        return std::nullopt;
    }
}

bool BleClient::MarkAuthenticated() noexcept {
    const auto address = impl_->last_response;
    impl_->last_response.reset();
    if (!address || !IsHealthy()) return false;
    std::lock_guard lock(impl_->scan->mutex);
    const auto* candidate = impl_->scan->Find(*address);
    if (!candidate || !candidate->Ready(AdvertisementMode::Armed, Clock::now())) return false;
    impl_->scan->authenticated = address;
    return true;
}

}  // namespace nearkey
