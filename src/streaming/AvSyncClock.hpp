#pragma once

#include "platform/timers/MonotonicClock.hpp"

#include <cstdint>

namespace titans::streaming {

class AvSyncClock {
public:
    explicit AvSyncClock(const platform::MonotonicClock& clock)
        : clock_(clock) {}

    void setVideoTimestamp(std::uint32_t timestamp) noexcept {
        videoTimestamp_ = timestamp;
    }
    void setAudioTimestamp(std::uint32_t timestamp) noexcept {
        audioTimestamp_ = timestamp;
    }
    [[nodiscard]] std::int64_t offsetMilliseconds() const noexcept {
        return static_cast<std::int64_t>(videoTimestamp_) -
               static_cast<std::int64_t>(audioTimestamp_);
    }

private:
    const platform::MonotonicClock& clock_;
    std::uint32_t videoTimestamp_ = 0;
    std::uint32_t audioTimestamp_ = 0;
};

} // namespace titans::streaming
