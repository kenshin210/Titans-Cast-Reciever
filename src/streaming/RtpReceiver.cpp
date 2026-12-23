#include "streaming/RtpReceiver.hpp"

namespace titans::streaming {

RtpReceiver::RtpReceiver(std::uint16_t port) : port_(port) {}
RtpReceiver::~RtpReceiver() { stop(); }

bool RtpReceiver::start(PacketCallback callback, std::string* errorOut) {
    if (running_) return true;
    callback_ = std::move(callback);
    running_.store(true);
    thread_ = std::thread(&RtpReceiver::receiveLoop, this);
    (void)errorOut;
    return true;
}

void RtpReceiver::stop() noexcept {
    if (!running_) return;
    running_.store(false);
    if (thread_.joinable()) thread_.join();
}

bool RtpReceiver::isRunning() const noexcept { return running_; }
std::uint64_t RtpReceiver::packetsReceived() const noexcept { return packetsReceived_; }
std::uint64_t RtpReceiver::packetsDropped() const noexcept { return packetsDropped_; }

void RtpReceiver::receiveLoop() {
    platform::SocketError error;
    auto socket = platform::SocketProvider::createUdpSocket(
        "0.0.0.0", port_, true, true, &error);
    if (!socket) { running_.store(false); return; }
    std::uint16_t previousSequence = 0;
    bool haveSequence = false;
    while (running_) {
        if (!socket->waitReadable(100)) continue;
        platform::DatagramResult result = socket->recvFrom(65535);
        if (!result.ok() || result.wouldBlock || result.data.size() < 12) continue;
        const auto& data = result.data;
        if ((data[0] >> 6) != 2) continue;
        const std::uint8_t csrcCount = data[0] & 0x0f;
        std::size_t headerSize = 12u + csrcCount * 4u;
        if (data.size() < headerSize) continue;
        if ((data[0] & 0x10) != 0) {
            if (headerSize + 4u > data.size()) continue;
            std::size_t extensionLength =
                (static_cast<std::size_t>(data[headerSize + 2]) << 8) |
                data[headerSize + 3];
            headerSize += 4u + extensionLength * 4u;
            if (data.size() < headerSize) continue;
        }
        RtpPacket packet;
        packet.payloadType = data[1] & 0x7f;
        packet.marker = (data[1] & 0x80) != 0;
        packet.sequence =
            (static_cast<std::uint16_t>(data[2]) << 8) | data[3];
        packet.timestamp =
            (static_cast<std::uint32_t>(data[4]) << 24) |
            (static_cast<std::uint32_t>(data[5]) << 16) |
            (static_cast<std::uint32_t>(data[6]) << 8) | data[7];
        packet.ssrc =
            (static_cast<std::uint32_t>(data[8]) << 24) |
            (static_cast<std::uint32_t>(data[9]) << 16) |
            (static_cast<std::uint32_t>(data[10]) << 8) | data[11];
        packet.payload.assign(data.begin() + headerSize, data.end());
        if (haveSequence &&
            packet.sequence != static_cast<std::uint16_t>(previousSequence + 1)) {
            packetsDropped_.fetch_add(1);
        }
        previousSequence = packet.sequence;
        haveSequence = true;
        packetsReceived_.fetch_add(1);
        if (callback_) callback_(packet);
    }
}

} // namespace titans::streaming
