#pragma once

#include <chrono>
#include <cstdint>
#include <mutex>

namespace titans::platform {

class MonotonicClock {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    using Duration = Clock::duration;

    virtual ~MonotonicClock() = default;

    virtual TimePoint now() const noexcept = 0;

    std::int64_t nowMs() const noexcept;
    std::int64_t nowUs() const noexcept;
};

class SystemMonotonicClock final : public MonotonicClock {
public:
    TimePoint now() const noexcept override;
};

class FakeMonotonicClock final : public MonotonicClock {
public:
    explicit FakeMonotonicClock(TimePoint initial = TimePoint{});

    TimePoint now() const noexcept override;
    void advance(std::chrono::milliseconds delta) noexcept;
    void advanceUs(std::chrono::microseconds delta) noexcept;
    void set(TimePoint value) noexcept;

private:
    mutable std::mutex mutex_;
    TimePoint current_;
};

class Deadline {
public:
    Deadline(const MonotonicClock& clock, std::chrono::milliseconds timeout);

    bool expired() const noexcept;
    std::chrono::milliseconds remaining() const noexcept;
    MonotonicClock::TimePoint target() const noexcept { return target_; }

private:
    const MonotonicClock* clock_;
    MonotonicClock::TimePoint target_;
};

} // namespace titans::platform
