#pragma once

#include "platform/network/SocketProvider.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace titans::streaming {

struct RtpPacket {
    std::uint16_t sequence = 0;
    std::uint32_t timestamp = 0;
    std::uint32_t ssrc = 0;
    std::uint8_t payloadType = 0;
    bool marker = false;
    std::vector<std::uint8_t> payload;
};

class RtpReceiver {
public:
    using PacketCallback = std::function<void(const RtpPacket&)>;
    explicit RtpReceiver(std::uint16_t port = 2344);
    ~RtpReceiver();

    bool start(PacketCallback callback = {}, std::string* errorOut = nullptr);
    void stop() noexcept;
    bool isRunning() const noexcept;
    std::uint64_t packetsReceived() const noexcept;
    std::uint64_t packetsDropped() const noexcept;

private:
    void receiveLoop();
    std::uint16_t port_;
    std::atomic_bool running_{false};
    std::thread thread_;
    PacketCallback callback_;
    std::atomic<std::uint64_t> packetsReceived_{0};
    std::atomic<std::uint64_t> packetsDropped_{0};
};

} // namespace titans::streaming
