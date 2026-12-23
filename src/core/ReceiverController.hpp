#pragma once

#include "cast/ApplicationRegistry.hpp"
#include "cast/CastServer.hpp"
#include "cast/OpenScreenReceiver.hpp"
#include "cast/SessionManager.hpp"
#include "cast/VirtualConnectionRouter.hpp"
#include "cast/authentication/CertManager.hpp"
#include "core/ConfigManager.hpp"
#include "discovery/CastAdvertiser.hpp"
#include "discovery/DialServer.hpp"
#include "discovery/DiscoveryService.hpp"
#include "platform/network/NetworkInterfaceProvider.hpp"
#include "streaming/RtpReceiver.hpp"
#include "media/MediaPipeline.hpp"
#include "media/MediaPlayerService.hpp"

#include <atomic>
#include <mutex>

namespace titans::core {

class ReceiverController {
public:
    explicit ReceiverController(const ReceiverConfig& config);
    ~ReceiverController();

    bool start(std::string* errorOut = nullptr);
    void stop() noexcept;
    bool isRunning() const noexcept;
    util::Json status() const;

private:
    void handleCastMessage(std::uint64_t connectionId,
                           const cast::CastMessage& message);
    void sendReceiverStatus(std::uint64_t connectionId);
    bool startNative(std::string* errorOut);
    bool startOpenScreen(std::string* errorOut);
    // Starts the Default Media Receiver; returns the relay socket path for
    // cast_receiver, or "" if it is disabled or unavailable (not fatal).
    std::string startMediaPlayer();
    // Starts the DIAL server (YouTube "smart TV" launches); not fatal.
    void startDial(const platform::NetworkInterface& iface);
    [[nodiscard]] bool usesOpenScreen() const noexcept;

    ReceiverConfig config_;
    std::atomic_bool running_{false};
    mutable std::mutex mutex_;
    cast::ApplicationRegistry applications_;
    cast::SessionManager sessions_;
    cast::VirtualConnectionRouter router_;
    cast::CertManager certs_;
    discovery::DiscoveryService discovery_;
    cast::CastServer server_;
    streaming::RtpReceiver rtp_;
    media::MediaPipeline mediaPipeline_;
    media::MediaPlayerService mediaPlayer_;
    cast::OpenScreenReceiver openscreen_;
    discovery::CastAdvertiser advertiser_;
    discovery::DialServer dial_;
    std::string dialProblem_;
    bool dialAppsAdded_ = false;
};

} // namespace titans::core
