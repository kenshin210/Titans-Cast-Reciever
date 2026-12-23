#pragma once

#include "utilities/Json.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>

namespace titans::core {

struct MetricsSnapshot {
    std::uint64_t sessionsStarted = 0;
    std::uint64_t sessionsFailed = 0;
    std::uint64_t videoFramesDecoded = 0;
    std::uint64_t videoFramesDropped = 0;
    std::uint64_t audioFramesDecoded = 0;
    std::uint64_t audioUnderruns = 0;
    std::uint64_t packetsReceived = 0;
    std::uint64_t packetsLost = 0;
    std::uint64_t bytesReceived = 0;
    double avgVideoDecodeMs = 0.0;
    double jitterMs = 0.0;
    double avSyncOffsetMs = 0.0;

    [[nodiscard]] util::Json toJson() const;
};

class Metrics {
public:
    void recordSessionStarted() noexcept;
    void recordSessionFailed() noexcept;
    void recordVideoFrameDecoded(double decodeMs) noexcept;
    void recordVideoFrameDropped() noexcept;
    void recordAudioFrameDecoded() noexcept;
    void recordAudioUnderrun() noexcept;
    void recordPacketReceived(std::size_t bytes) noexcept;
    void recordPacketsLost(std::uint64_t count) noexcept;
    void setJitterMs(double jitterMs) noexcept;
    void setAvSyncOffsetMs(double offsetMs) noexcept;

    [[nodiscard]] MetricsSnapshot snapshot() const;
    void reset();

private:
    std::atomic<std::uint64_t> sessionsStarted_{0};
    std::atomic<std::uint64_t> sessionsFailed_{0};
    std::atomic<std::uint64_t> videoFramesDecoded_{0};
    std::atomic<std::uint64_t> videoFramesDropped_{0};
    std::atomic<std::uint64_t> audioFramesDecoded_{0};
    std::atomic<std::uint64_t> audioUnderruns_{0};
    std::atomic<std::uint64_t> packetsReceived_{0};
    std::atomic<std::uint64_t> packetsLost_{0};
    std::atomic<std::uint64_t> bytesReceived_{0};

    mutable std::mutex statsMutex_;
    double totalVideoDecodeMs_ = 0.0;
    double jitterMs_ = 0.0;
    double avSyncOffsetMs_ = 0.0;
};

} // namespace titans::core
