#pragma once

#include "core/Events.hpp"

#include <cstdint>
#include <functional>
#include <mutex>
#include <unordered_map>

namespace titans::core {

class EventBus;

class ScopedSubscription {
public:
    ScopedSubscription() = default;
    ScopedSubscription(EventBus* bus, std::uint64_t id) noexcept;
    ~ScopedSubscription();

    ScopedSubscription(const ScopedSubscription&) = delete;
    ScopedSubscription& operator=(const ScopedSubscription&) = delete;

    ScopedSubscription(ScopedSubscription&& other) noexcept;
    ScopedSubscription& operator=(ScopedSubscription&& other) noexcept;

    void reset() noexcept;
    [[nodiscard]] bool active() const noexcept { return bus_ != nullptr && id_ != 0; }

private:
    EventBus* bus_ = nullptr;
    std::uint64_t id_ = 0;
};

class EventBus {
public:
    using Handler = std::function<void(const EventEnvelope&)>;

    EventBus() = default;

    [[nodiscard]] std::uint64_t subscribe(Handler handler);
    [[nodiscard]] ScopedSubscription subscribeScoped(Handler handler);
    void unsubscribe(std::uint64_t subscriptionId);

    void publish(EventPayload payload);

    [[nodiscard]] std::size_t subscriberCount() const;
    [[nodiscard]] std::uint64_t publishedCount() const;

private:
    mutable std::mutex mutex_;
    std::uint64_t nextSubscriptionId_ = 1;
    std::uint64_t nextSequenceNumber_ = 1;
    std::unordered_map<std::uint64_t, Handler> subscribers_;
};

} // namespace titans::core
