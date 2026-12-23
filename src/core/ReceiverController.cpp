#include "core/ReceiverController.hpp"

#include "cast/applications/MirroringApplication.hpp"
#include "media/YouTubeTvApp.hpp"
#include "platform/logging/Logger.hpp"

#include <cstdlib>
#include <filesystem>

namespace titans::core {

ReceiverController::ReceiverController(const ReceiverConfig& config)
    : config_(config),
      sessions_(config.allowSessionTakeover),
      certs_(config.certDir.empty() ? ConfigManager::defaultCertDir() : config.certDir,
             config.receiverName),
      server_("0.0.0.0", config.castPort,
              certs_.certificatePath(), certs_.privateKeyPath()),
      rtp_(config.streamingUdpPort) {}

ReceiverController::~ReceiverController() { stop(); }

bool ReceiverController::usesOpenScreen() const noexcept {
    return config_.backend == "openscreen";
}

bool ReceiverController::start(std::string* errorOut) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (running_) return true;
    const bool ok = usesOpenScreen() ? startOpenScreen(errorOut) : startNative(errorOut);
    if (ok) running_.store(true);
    return ok;
}

bool ReceiverController::startOpenScreen(std::string* errorOut) {
    std::vector<std::string> searched;
    const std::string executable =
        cast::OpenScreenReceiver::locateExecutable(config_.openscreenReceiverPath, &searched);
    if (executable.empty()) {
        if (errorOut) {
            *errorOut = "Open Screen cast_receiver not found (run scripts/bootstrap_openscreen.sh, "
                        "or set openscreen_receiver_path). Searched:";
            for (const std::string& path : searched) *errorOut += " " + path;
        }
        return false;
    }

    platform::NetworkInterfaceProvider interfaces;
    std::optional<platform::NetworkInterface> iface =
        interfaces.selectInterface(config_.networkInterface);
    if (!iface || iface->name.empty()) {
        if (errorOut) {
            *errorOut = "No usable network interface found for '" + config_.networkInterface + "'";
        }
        return false;
    }

    cast::OpenScreenReceiverOptions options;
    options.executable = executable;
    options.interfaceName = iface->name;
    options.friendlyName = config_.receiverName;
    options.port = config_.castPort;
    options.certificateDirectory =
        config_.certDir.empty() ? ConfigManager::defaultCertDir() : config_.certDir;
    options.verbose = config_.loggingLevel == "trace" || config_.loggingLevel == "debug";
    const std::string mediaSocket = startMediaPlayer();
    if (!mediaSocket.empty()) options.environment.emplace_back("TITANS_MEDIA_SOCKET", mediaSocket);
    if (!openscreen_.start(options, errorOut)) {
        mediaPlayer_.stop();
        return false;
    }

    discovery::CastAdvertisement ad;
    ad.friendlyName = config_.receiverName;
    ad.deviceId = config_.deviceId.empty() ? ConfigManager::generateStableDeviceId()
                                           : config_.deviceId;
    ad.port = config_.castPort;
    ad.interfaceIpv4 = iface->ipv4Address;
    // TITANS_MDNS_BACKEND=avahi|builtin overrides auto-selection.
    discovery::CastAdvertiser::Mode mdnsMode = discovery::CastAdvertiser::Mode::Auto;
    if (const char* forced = std::getenv("TITANS_MDNS_BACKEND")) {
        if (std::string(forced) == "avahi") mdnsMode = discovery::CastAdvertiser::Mode::Avahi;
        else if (std::string(forced) == "builtin") mdnsMode = discovery::CastAdvertiser::Mode::Builtin;
    }
    if (!advertiser_.start(ad, mdnsMode, errorOut)) {
        openscreen_.stop();
        mediaPlayer_.stop();
        return false;
    }
    startDial(*iface);

    platform::Logger::instance().info(
        "receiver", "Titans Cast receiver started (Open Screen backend)",
        {{"interface", iface->name},
         {"port", std::to_string(config_.castPort)},
         {"chrome", openscreen_.chromeLaunchCommand()}});
    platform::Logger::instance().info(
        "receiver",
        "Screen mirroring is decoded and shown by Open Screen itself; fullscreen, "
        "display_index, audio_device and hardware_decode apply only to cast videos "
        "(mpv); max_resolution, streaming_udp_port, lan_only and max_connections "
        "do not apply to this backend");
    return true;
}

std::string ReceiverController::startMediaPlayer() {
    if (!config_.mediaPlayer) return {};
    const std::string mpv = platform::ProcessManager::findExecutable(config_.mpvPath);
    if (mpv.empty()) {
        platform::Logger::instance().warn(
            "receiver", "mpv not found: casting videos (Default Media Receiver) is disabled; "
                        "install it with: sudo pacman -S mpv",
            {{"mpv_path", config_.mpvPath}});
        return {};
    }
    const std::string ipcPath =
        config_.ipcSocketPath.empty() ? ConfigManager::defaultIpcSocketPath() : config_.ipcSocketPath;
    const std::filesystem::path dir = std::filesystem::path(ipcPath).parent_path();
    media::MediaPlayerOptions options;
    options.socketPath = (dir / "titans-cast-media.sock").string();
    options.mpv.executable = mpv;
    options.mpv.ipcSocketPath = (dir / "titans-cast-mpv.sock").string();
    options.mpv.fullscreen = config_.fullscreen;
    options.mpv.hardwareDecode = config_.hardwareDecode;
    options.mpv.audioDevice = config_.audioDevice;
    options.mpv.displayIndex = config_.displayIndex;
    std::string error;
    if (!mediaPlayer_.start(options, &error)) {
        platform::Logger::instance().warn(
            "receiver", "Default Media Receiver unavailable", {{"error", error}});
        return {};
    }
    return options.socketPath;
}

void ReceiverController::startDial(const platform::NetworkInterface& iface) {
    dialProblem_.clear();
    if (!config_.dialEnabled) {
        dialProblem_ = "disabled in config";
        return;
    }
    const std::string browser = platform::ProcessManager::findExecutable(config_.browserPath);
    if (browser.empty()) {
        dialProblem_ = "browser not found: " + config_.browserPath;
        platform::Logger::instance().warn(
            "receiver", "Firefox not found: YouTube app launches (DIAL) are disabled",
            {{"browser_path", config_.browserPath}});
        return;
    }
    media::YouTubeTvOptions youtube;
    youtube.browserExecutable = browser;
    const char* dataHome = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    const std::filesystem::path base =
        dataHome && *dataHome ? std::filesystem::path(dataHome)
                              : std::filesystem::path(home ? home : "/tmp") / ".local/share";
    youtube.profileDirectory = base / "titans-cast" / "youtube-tv-profile";
    if (!dialAppsAdded_) { // dial_ keeps its apps across stop()/start()
        dial_.addApplication(std::make_shared<media::YouTubeTvApp>(youtube));
        dialAppsAdded_ = true;
    }

    discovery::DialServerOptions options;
    options.friendlyName = config_.receiverName;
    options.uuid = discovery::DialServer::uuidFromDeviceId(
        config_.deviceId.empty() ? ConfigManager::generateStableDeviceId() : config_.deviceId);
    options.interfaceIpv4 = iface.ipv4Address;
    options.interfaceNetmask = iface.ipv4Netmask;
    options.httpPort = config_.dialPort;
    std::string error;
    if (!dial_.start(options, &error)) {
        dialProblem_ = error;
        platform::Logger::instance().warn("receiver", "DIAL server unavailable", {{"error", error}});
    }
}

bool ReceiverController::startNative(std::string* errorOut) {
    if (!certs_.ensureCertificate(errorOut)) return false;

    platform::NetworkInterfaceProvider interfaces;
    std::optional<platform::NetworkInterface> iface =
        interfaces.selectInterface(config_.networkInterface);
    std::string ipv4 = iface && !iface->ipv4Address.empty()
                           ? iface->ipv4Address
                           : "127.0.0.1";

    discovery::DnsSdRecord record;
    record.instanceName = config_.receiverName;
    record.hostName = "titans-cast.local";
    record.port = config_.castPort;
    record.txt = {
        {"fn", config_.receiverName},
        {"md", "Titans"},
        {"id", config_.deviceId.empty()
                   ? ConfigManager::generateStableDeviceId()
                   : config_.deviceId},
        {"ve", "07"},
        {"ca", "4101"},
        {"ic", "/setup/device_icon.png"},
        {"rs", ""},
    };
    discovery_.setInterface(ipv4);
    if (!discovery_.start(record)) {
        if (errorOut) *errorOut = "Unable to start Cast mDNS discovery";
        return false;
    }

    if (!server_.start(
            [this](std::uint64_t id, const cast::CastMessage& message) {
                handleCastMessage(id, message);
            },
            errorOut)) {
        discovery_.stop();
        if (errorOut && errorOut->empty()) *errorOut = "Unable to start Cast TLS server";
        return false;
    }
    rtp_.start([this](const streaming::RtpPacket& packet) {
        mediaPipeline_.feedVideo(packet.payload.data(), packet.payload.size());
    });
    mediaPipeline_.start(config_.videoEnabled,
                         config_.audioEnabled,
                         config_.fullscreen,
                         config_.displayIndex,
                         config_.audioDevice);
    platform::Logger::instance().info(
        "receiver",
        "Titans Cast receiver started",
        {{"interface", ipv4},
         {"port", std::to_string(config_.castPort)}});
    return true;
}

void ReceiverController::stop() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!running_) return;
    running_.store(false);
    if (usesOpenScreen()) {
        dial_.stop();
        advertiser_.stop();
        openscreen_.stop();
        mediaPlayer_.stop();
        return;
    }
    discovery_.stop();
    server_.stop();
    rtp_.stop();
    mediaPipeline_.stop();
}

bool ReceiverController::isRunning() const noexcept {
    if (!running_) return false;
    if (usesOpenScreen()) {
        const cast::OpenScreenState state = openscreen_.state();
        return state != cast::OpenScreenState::Failed &&
               state != cast::OpenScreenState::Stopped;
    }
    return discovery_.isRunning() && server_.isRunning();
}

util::Json ReceiverController::status() const {
    util::Json result = util::Json::object();
    result["running"] = isRunning();
    result["receiverName"] = config_.receiverName;
    result["castPort"] = static_cast<std::int64_t>(config_.castPort);
    result["backend"] = config_.backend;
    if (usesOpenScreen()) {
        util::Json os = openscreen_.status();
        result["state"] = os.at("state");
        result["streaming"] = os.at("state").asString() == "streaming";
        result["openscreen"] = os;
        result["mediaPlayer"] = mediaPlayer_.status();
        util::Json dial = dial_.status();
        if (!dialProblem_.empty()) dial["problem"] = dialProblem_;
        result["dial"] = dial;
        util::Json discovery = util::Json::object();
        discovery["backend"] = advertiser_.backendName();
        discovery["running"] = advertiser_.isRunning();
        discovery["established"] = advertiser_.established();
        result["discovery"] = discovery;
        return result;
    }
    result["activeSessions"] = static_cast<std::int64_t>(sessions_.activeCount());
    result["connections"] = static_cast<std::int64_t>(server_.connectionCount());
    result["rtpPackets"] = static_cast<std::int64_t>(rtp_.packetsReceived());
    result["rtpDropped"] = static_cast<std::int64_t>(rtp_.packetsDropped());
    return result;
}

void ReceiverController::sendReceiverStatus(std::uint64_t connectionId) {
    cast::CastMessage status;
    status.sourceId = "receiver-0";
    status.destinationId = "*";
    status.namespaceName = "urn:x-cast:com.google.cast.receiver";
    status.payloadType = cast::PayloadType::String;
    util::Json payload = util::Json::object();
    payload["type"] = "RECEIVER_STATUS";
    payload["requestId"] = 0;
    util::Json applications = util::Json::array();
    for (const cast::CastApplication& app : applications_.applications()) {
        util::Json entry = util::Json::object();
        entry["appId"] = app.appId;
        entry["displayName"] = app.name;
        entry["statusText"] = "Ready";
        applications.pushBack(entry);
    }
    util::Json receiver = util::Json::object();
    receiver["friendlyName"] = config_.receiverName;
    receiver["applications"] = applications;
    if (auto session = sessions_.findFirst()) {
        if (auto app = applications_.findById(session->appId)) {
            util::Json runningApplication = util::Json::object();
            runningApplication["appId"] = app->appId;
            runningApplication["displayName"] = app->name;
            runningApplication["statusText"] = "Running";
            runningApplication["sessionId"] = session->sessionId;
            runningApplication["transportId"] = "transport-" + session->sessionId;
            receiver["runningApplication"] = runningApplication;
        }
    }
    receiver["isActiveInput"] = true;
    receiver["isStandBy"] = false;
    payload["status"] = receiver;
    status.payloadUtf8 = payload.dump();
    server_.send(connectionId, status);
}


void ReceiverController::handleCastMessage(std::uint64_t connectionId,
                                           const cast::CastMessage& message) {
    router_.connect(message.sourceId, message.destinationId, message.namespaceName);

    if (message.namespaceName == "urn:x-cast:com.google.cast.receiver") {
        util::Json payload = message.jsonPayload();
        const std::string type = payload.contains("type")
                                     ? payload.at("type").asString()
                                     : "";
        if (type == "GET_STATUS") {
            sendReceiverStatus(connectionId);
        } else if (type == "LAUNCH") {
            const std::string appId = payload.contains("appId")
                                          ? payload.at("appId").asString()
                                          : "";
            auto app = applications_.findById(appId);
            if (app) {
                const auto session =
                    sessions_.startSession(appId, message.sourceId);
                if (session) {
                    cast::CastMessage launchStatus;
                    launchStatus.sourceId = "receiver-0";
                    launchStatus.destinationId = message.sourceId;
                    launchStatus.namespaceName =
                        "urn:x-cast:com.google.cast.receiver";
                    launchStatus.payloadType = cast::PayloadType::String;
                    util::Json response = util::Json::object();
                    response["type"] = "RECEIVER_STATUS";
                    response["requestId"] = payload.contains("requestId")
                                                ? payload.at("requestId").asInt()
                                                : 0;
                    util::Json runningApplication = util::Json::object();
                    runningApplication["appId"] = appId;
                    runningApplication["displayName"] = app->name;
                    runningApplication["statusText"] = "Running";
                    runningApplication["sessionId"] = session->sessionId;
                    runningApplication["transportId"] = "transport-" + session->sessionId;
                    util::Json receiver = util::Json::object();
                    receiver["friendlyName"] = config_.receiverName;
                    receiver["runningApplication"] = runningApplication;
                    receiver["isActiveInput"] = true;
                    receiver["isStandBy"] = false;
                    response["status"] = receiver;
                    launchStatus.payloadUtf8 = response.dump();
                    server_.send(connectionId, launchStatus);
                    sendReceiverStatus(connectionId);
                }
            }
        } else if (type == "STOP") {
            sessions_.endSessionsBySenderId(message.sourceId);
            router_.disconnect(message.sourceId, message.destinationId);
        }
    } else if (message.namespaceName ==
               cast::MirroringApplication::kNamespace ||
               message.namespaceName ==
               "urn:x-cast:com.google.cast.cast-assembly") {
        cast::MirroringApplication mirroring;
        if (mirroring.supportsOffer(message)) {
            cast::CastMessage answer;
            answer.sourceId = "receiver-0";
            answer.destinationId = message.sourceId;
            answer.namespaceName = message.namespaceName;
            answer.payloadType = cast::PayloadType::String;
            answer.payloadUtf8 = mirroring.createAnswer(message.jsonPayload()).dump();
            server_.send(connectionId, answer);
        }
    } else if (message.namespaceName ==
               "urn:x-cast:com.google.cast.media") {
        util::Json payload = message.jsonPayload();
        util::Json response = util::Json::object();
        response["type"] = "MEDIA_STATUS";
        response["requestId"] = payload.contains("requestId")
                                    ? payload.at("requestId").asInt()
                                    : 0;
        util::Json statusEntry = util::Json::object();
        statusEntry["mediaSessionId"] = 1;
        statusEntry["playbackRate"] = 1.0;
        statusEntry["playerState"] = "PLAYING";
        statusEntry["idleReason"] = "NONE";
        statusEntry["currentTime"] = 0.0;
        util::Json statuses = util::Json::array();
        statuses.pushBack(statusEntry);
        response["status"] = statuses;
        cast::CastMessage mediaStatus;
        mediaStatus.sourceId = "receiver-0";
        mediaStatus.destinationId = message.sourceId;
        mediaStatus.namespaceName = message.namespaceName;
        mediaStatus.payloadType = cast::PayloadType::String;
        mediaStatus.payloadUtf8 = response.dump();
        server_.send(connectionId, mediaStatus);
    } else if (message.namespaceName ==
               "urn:x-cast:com.google.cast.tp.heartbeat") {
        util::Json payload = message.jsonPayload();
        if (payload.contains("type") &&
            payload.at("type").asString() == "PING") {
            cast::CastMessage pong;
            pong.sourceId = "receiver-0";
            pong.destinationId = message.sourceId;
            pong.namespaceName = message.namespaceName;
            pong.payloadType = cast::PayloadType::String;
            pong.payloadUtf8 = R"({"type":"PONG"})";
            server_.send(connectionId, pong);
        }
    } else if (message.namespaceName ==
               "urn:x-cast:com.google.cast.tp.connection") {
        util::Json payload = message.jsonPayload();
        if (payload.contains("type") &&
            payload.at("type").asString() == "CONNECT") {
            router_.connect(message.sourceId, message.destinationId,
                            message.namespaceName);
        }
    }
}

} // namespace titans::core
