#pragma once

#include "streaming/Aes128CtrDecryptor.hpp"
#include "streaming/FrameReassembler.hpp"

#include <array>
#include <optional>
#include <string>

namespace titans::streaming {

struct StreamCapabilities {
    std::string videoCodec = "h264";
    std::string audioCodec = "opus";
    int width = 1920;
    int height = 1080;
};

class StreamingSession {
public:
    bool configure(const StreamCapabilities& capabilities,
                   const std::array<std::uint8_t, 16>& aesKey,
                   const std::array<std::uint8_t, 16>& aesIv);
    bool addPacket(const RtpPacket& packet,
                   std::vector<std::uint8_t>* completeFrame);
    void stop() noexcept;
    [[nodiscard]] const StreamCapabilities& capabilities() const noexcept;
    [[nodiscard]] bool isActive() const noexcept;

private:
    StreamCapabilities capabilities_;
    Aes128CtrDecryptor decryptor_;
    FrameReassembler reassembler_;
    bool active_ = false;
};

} // namespace titans::streaming
