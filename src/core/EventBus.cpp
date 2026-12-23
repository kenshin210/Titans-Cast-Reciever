#include "core/EventBus.hpp"

#include <vector>

namespace titans::core {

std::string eventTypeName(const EventPayload& payload) {
    return std::visit(
        [](const auto& ev) -> std::string {
            using T = std::decay_t<decltype(ev)>;
            if constexpr (std::is_same_v<T, ReceiverStartedEvent>) return "ReceiverStarted";
            else if constexpr (std::is_same_v<T, ReceiverStoppedEvent>) return "ReceiverStopped";
            else if constexpr (std::is_same_v<T, StateChangedEvent>) return "StateChanged";
            else if constexpr (std::is_same_v<T, ClientConnectedEvent>) return "ClientConnected";
            else if constexpr (std::is_same_v<T, AuthenticationSucceededEvent>) return "AuthenticationSucceeded";
            else if constexpr (std::is_same_v<T, AuthenticationFailedEvent>) return "AuthenticationFailed";
            else if constexpr (std::is_same_v<T, SessionStartedEvent>) return "SessionStarted";
            else if constexpr (std::is_same_v<T, SessionEndedEvent>) return "SessionEnded";
            else if constexpr (std::is_same_v<T, StreamStartedEvent>) return "StreamStarted";
            else if constexpr (std::is_same_v<T, StreamEndedEvent>) return "StreamEnded";
            else if constexpr (std::is_same_v<T, ClientDisconnectedEvent>) return "ClientDisconnected";
            else if constexpr (std::is_same_v<T, ReceiverErrorEvent>) return "ReceiverError";
            return "UnknownEvent";
        },
        payload);
}

ScopedSubscription::ScopedSubscription(EventBus* bus, std::uint64_t id) noexcept
    : bus_(bus), id_(id) {}

ScopedSubscription::~ScopedSubscription() {
    reset();
}

ScopedSubscription::ScopedSubscription(ScopedSubscription&& other) noexcept
    : bus_(other.bus_), id_(other.id_) {
    other.bus_ = nullptr;
    other.id_ = 0;
}

ScopedSubscription& ScopedSubscription::operator=(ScopedSubscription&& other) noexcept {
    if (this != &other) {
        reset();
        bus_ = other.bus_;
        id_ = other.id_;
        other.bus_ = nullptr;
        other.id_ = 0;
    }
    return *this;
}

void ScopedSubscription::reset() noexcept {
    if (bus_ != nullptr && id_ != 0) {
        bus_->unsubscribe(id_);
    }
    bus_ = nullptr;
    id_ = 0;
}

std::uint64_t EventBus::subscribe(Handler handler) {
    if (!handler) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const std::uint64_t id = nextSubscriptionId_++;
    subscribers_.emplace(id, std::move(handler));
    return id;
}

ScopedSubscription EventBus::subscribeScoped(Handler handler) {
    const std::uint64_t id = subscribe(std::move(handler));
    return ScopedSubscription(id != 0 ? this : nullptr, id);
}

void EventBus::unsubscribe(std::uint64_t subscriptionId) {
    std::lock_guard<std::mutex> lock(mutex_);
    subscribers_.erase(subscriptionId);
}

void EventBus::publish(EventPayload payload) {
    EventEnvelope envelope;
    std::vector<Handler> handlersSnapshot;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        envelope.sequenceNumber = nextSequenceNumber_++;
        envelope.timestamp = std::chrono::steady_clock::now();
        envelope.payload = std::move(payload);
        handlersSnapshot.reserve(subscribers_.size());
        for (const auto& [_, handler] : subscribers_) {
            handlersSnapshot.push_back(handler);
        }
    }

    for (const auto& handler : handlersSnapshot) {
        handler(envelope);
    }
}

std::size_t EventBus::subscriberCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return subscribers_.size();
}

std::uint64_t EventBus::publishedCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return nextSequenceNumber_ - 1;
}

} // namespace titans::core
