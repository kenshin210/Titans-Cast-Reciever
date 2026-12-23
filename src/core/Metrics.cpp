#include "core/Metrics.hpp"

namespace titans::core {

util::Json MetricsSnapshot::toJson() const {
    util::Json obj = util::Json::object();
    obj["sessions_started"] = sessionsStarted;
    obj["sessions_failed"] = sessionsFailed;
    obj["video_frames_decoded"] = videoFramesDecoded;
    obj["video_frames_dropped"] = videoFramesDropped;
    obj["audio_frames_decoded"] = audioFramesDecoded;
    obj["audio_underruns"] = audioUnderruns;
    obj["packets_received"] = packetsReceived;
    obj["packets_lost"] = packetsLost;
    obj["bytes_received"] = bytesReceived;
    obj["avg_video_decode_ms"] = avgVideoDecodeMs;
    obj["jitter_ms"] = jitterMs;
    obj["av_sync_offset_ms"] = avSyncOffsetMs;
    return obj;
}

void Metrics::recordSessionStarted() noexcept {
    sessionsStarted_.fetch_add(1, std::memory_order_relaxed);
}

void Metrics::recordSessionFailed() noexcept {
    sessionsFailed_.fetch_add(1, std::memory_order_relaxed);
}

void Metrics::recordVideoFrameDecoded(double decodeMs) noexcept {
    videoFramesDecoded_.fetch_add(1, std::memory_order_relaxed);
    std::lock_guard<std::mutex> lock(statsMutex_);
    totalVideoDecodeMs_ += decodeMs;
}

void Metrics::recordVideoFrameDropped() noexcept {
    videoFramesDropped_.fetch_add(1, std::memory_order_relaxed);
}

void Metrics::recordAudioFrameDecoded() noexcept {
    audioFramesDecoded_.fetch_add(1, std::memory_order_relaxed);
}

void Metrics::recordAudioUnderrun() noexcept {
    audioUnderruns_.fetch_add(1, std::memory_order_relaxed);
}

void Metrics::recordPacketReceived(std::size_t bytes) noexcept {
    packetsReceived_.fetch_add(1, std::memory_order_relaxed);
    bytesReceived_.fetch_add(static_cast<std::uint64_t>(bytes), std::memory_order_relaxed);
}

void Metrics::recordPacketsLost(std::uint64_t count) noexcept {
    packetsLost_.fetch_add(count, std::memory_order_relaxed);
}

void Metrics::setJitterMs(double jitterMs) noexcept {
    std::lock_guard<std::mutex> lock(statsMutex_);
    jitterMs_ = jitterMs;
}

void Metrics::setAvSyncOffsetMs(double offsetMs) noexcept {
    std::lock_guard<std::mutex> lock(statsMutex_);
    avSyncOffsetMs_ = offsetMs;
}

MetricsSnapshot Metrics::snapshot() const {
    MetricsSnapshot snap;
    snap.sessionsStarted = sessionsStarted_.load(std::memory_order_relaxed);
    snap.sessionsFailed = sessionsFailed_.load(std::memory_order_relaxed);
    snap.videoFramesDecoded = videoFramesDecoded_.load(std::memory_order_relaxed);
    snap.videoFramesDropped = videoFramesDropped_.load(std::memory_order_relaxed);
    snap.audioFramesDecoded = audioFramesDecoded_.load(std::memory_order_relaxed);
    snap.audioUnderruns = audioUnderruns_.load(std::memory_order_relaxed);
    snap.packetsReceived = packetsReceived_.load(std::memory_order_relaxed);
    snap.packetsLost = packetsLost_.load(std::memory_order_relaxed);
    snap.bytesReceived = bytesReceived_.load(std::memory_order_relaxed);

    std::lock_guard<std::mutex> lock(statsMutex_);
    if (snap.videoFramesDecoded > 0) {
        snap.avgVideoDecodeMs = totalVideoDecodeMs_ / static_cast<double>(snap.videoFramesDecoded);
    }
    snap.jitterMs = jitterMs_;
    snap.avSyncOffsetMs = avSyncOffsetMs_;
    return snap;
}

void Metrics::reset() {
    sessionsStarted_.store(0, std::memory_order_relaxed);
    sessionsFailed_.store(0, std::memory_order_relaxed);
    videoFramesDecoded_.store(0, std::memory_order_relaxed);
    videoFramesDropped_.store(0, std::memory_order_relaxed);
    audioFramesDecoded_.store(0, std::memory_order_relaxed);
    audioUnderruns_.store(0, std::memory_order_relaxed);
    packetsReceived_.store(0, std::memory_order_relaxed);
    packetsLost_.store(0, std::memory_order_relaxed);
    bytesReceived_.store(0, std::memory_order_relaxed);

    std::lock_guard<std::mutex> lock(statsMutex_);
    totalVideoDecodeMs_ = 0.0;
    jitterMs_ = 0.0;
    avSyncOffsetMs_ = 0.0;
}

} // namespace titans::core
