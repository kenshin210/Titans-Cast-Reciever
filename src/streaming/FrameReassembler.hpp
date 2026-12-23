#pragma once

#include "streaming/RtpReceiver.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace titans::streaming {

class FrameReassembler {
public:
    void reset() noexcept;
    [[nodiscard]] std::optional<std::vector<std::uint8_t>>
    addPacket(const RtpPacket& packet);

private:
    std::uint32_t timestamp_ = 0;
    bool frameStarted_ = false;
    std::uint16_t previousSequence_ = 0;
    std::vector<std::uint8_t> frame_;
};

} // namespace titans::streaming
