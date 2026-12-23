#include "platform/timers/MonotonicClock.hpp"

namespace titans::platform {

std::int64_t MonotonicClock::nowMs() const noexcept {
    return std::chrono::duration_cast<std::chrono::milliseconds>(now().time_since_epoch()).count();
}

std::int64_t MonotonicClock::nowUs() const noexcept {
    return std::chrono::duration_cast<std::chrono::microseconds>(now().time_since_epoch()).count();
}

MonotonicClock::TimePoint SystemMonotonicClock::now() const noexcept {
    return Clock::now();
}

FakeMonotonicClock::FakeMonotonicClock(TimePoint initial) : current_(initial) {}

MonotonicClock::TimePoint FakeMonotonicClock::now() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return current_;
}

void FakeMonotonicClock::advance(std::chrono::milliseconds delta) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    current_ += delta;
}

void FakeMonotonicClock::advanceUs(std::chrono::microseconds delta) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    current_ += delta;
}

void FakeMonotonicClock::set(TimePoint value) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    current_ = value;
}

Deadline::Deadline(const MonotonicClock& clock, std::chrono::milliseconds timeout)
    : clock_(&clock), target_(clock.now() + timeout) {}

bool Deadline::expired() const noexcept {
    return clock_->now() >= target_;
}

std::chrono::milliseconds Deadline::remaining() const noexcept {
    const auto now = clock_->now();
    if (now >= target_) {
        return std::chrono::milliseconds{0};
    }
    return std::chrono::duration_cast<std::chrono::milliseconds>(target_ - now);
}

} // namespace titans::platform
