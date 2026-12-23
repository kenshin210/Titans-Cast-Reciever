#include "streaming/StreamingSession.hpp"

namespace titans::streaming {

bool StreamingSession::configure(const StreamCapabilities& capabilities,
                                 const std::array<std::uint8_t, 16>& aesKey,
                                 const std::array<std::uint8_t, 16>& aesIv) {
    if (!decryptor_.setKeyIv(aesKey, aesIv)) return false;
    capabilities_ = capabilities;
    reassembler_.reset();
    active_ = true;
    return true;
}

bool StreamingSession::addPacket(const RtpPacket& packet,
                                 std::vector<std::uint8_t>* completeFrame) {
    if (!active_ || !completeFrame) return false;
    std::vector<std::uint8_t> decrypted;
    if (!decryptor_.decrypt(packet.payload.data(), packet.payload.size(), decrypted)) {
        return false;
    }
    RtpPacket decryptedPacket = packet;
    decryptedPacket.payload = std::move(decrypted);
    auto frame = reassembler_.addPacket(decryptedPacket);
    if (!frame) return true;
    *completeFrame = std::move(*frame);
    return true;
}

void StreamingSession::stop() noexcept {
    active_ = false;
    reassembler_.reset();
}

const StreamCapabilities& StreamingSession::capabilities() const noexcept {
    return capabilities_;
}

bool StreamingSession::isActive() const noexcept { return active_; }

} // namespace titans::streaming
