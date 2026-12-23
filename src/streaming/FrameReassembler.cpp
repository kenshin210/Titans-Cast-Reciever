#include "streaming/FrameReassembler.hpp"

namespace titans::streaming {

void FrameReassembler::reset() noexcept {
    frameStarted_ = false;
    frame_.clear();
}

std::optional<std::vector<std::uint8_t>>
FrameReassembler::addPacket(const RtpPacket& packet) {
    if (!frameStarted_) {
        frameStarted_ = true;
        timestamp_ = packet.timestamp;
        previousSequence_ = packet.sequence;
    } else if (packet.timestamp != timestamp_) {
        timestamp_ = packet.timestamp;
        frame_.clear();
        previousSequence_ = packet.sequence;
    } else if (packet.sequence !=
               static_cast<std::uint16_t>(previousSequence_ + 1)) {
        frame_.clear();
        previousSequence_ = packet.sequence;
        frame_.insert(frame_.end(), packet.payload.begin(), packet.payload.end());
        return std::nullopt;
    }
    previousSequence_ = packet.sequence;
    frame_.insert(frame_.end(), packet.payload.begin(), packet.payload.end());

    if (!packet.marker) return std::nullopt;
    std::vector<std::uint8_t> completed = std::move(frame_);
    frame_.clear();
    frameStarted_ = false;
    return completed;
}

} // namespace titans::streaming
