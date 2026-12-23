#include "discovery/CastAdvertiser.hpp"

#include "platform/logging/Logger.hpp"

#include <filesystem>

namespace titans::discovery {

namespace {
constexpr const char* kModule = "discovery";
constexpr const char* kAvahiSocket = "/run/avahi-daemon/socket";
} // namespace

std::string CastAdvertisement::instanceName() const {
    // Same shape as Open Screen's ReceiverInfo::GetInstanceId():
    // "<model name>-<id without hyphens>", truncated to one DNS label.
    std::string id = deviceId;
    std::erase(id, '-');
    std::string name = modelName;
    for (char& c : name) {
        if (c == '.') c = ' ';
    }
    if (!name.empty() && !id.empty()) name.push_back('-');
    name += id;
    if (name.empty()) name = "Titans Cast";
    return name.substr(0, 63);
}

std::map<std::string, std::string> CastAdvertisement::txt() const {
    return {
        {"id", deviceId},
        {"ve", std::to_string(protocolVersion)},
        {"ca", std::to_string(capabilities)},
        {"st", std::to_string(status)},
        {"fn", friendlyName},
        {"md", modelName},
    };
}

CastAdvertiser::~CastAdvertiser() { stop(); }

bool CastAdvertiser::avahiAvailable() {
    std::error_code ec;
    return !platform::ProcessManager::findExecutable("avahi-publish").empty() &&
           std::filesystem::exists(kAvahiSocket, ec);
}

std::vector<std::string> CastAdvertiser::avahiArguments(const CastAdvertisement& ad) {
    // --no-fail keeps it alive (and re-registers) across avahi-daemon restarts.
    std::vector<std::string> args = {"--service", "--no-fail", ad.instanceName(),
                                     "_googlecast._tcp", std::to_string(ad.port)};
    for (const auto& [key, value] : ad.txt()) args.push_back(key + "=" + value);
    return args;
}

bool CastAdvertiser::start(const CastAdvertisement& ad, Mode mode, std::string* errorOut) {
    stop();
    if (ad.deviceId.empty() || ad.friendlyName.empty() || ad.port == 0) {
        if (errorOut) *errorOut = "Cast advertisement needs a device id, friendly name and port";
        return false;
    }
    const bool useAvahi = mode == Mode::Avahi || (mode == Mode::Auto && avahiAvailable());
    if (useAvahi) {
        platform::ProcessSpec spec;
        spec.executable = "avahi-publish";
        spec.arguments = avahiArguments(ad);
        spec.maxRestarts = 10;
        established_.store(false);
        const bool ok = avahi_.start(
            spec,
            [this](const std::string& line) {
                // "Established under name '...'" once the record is live.
                if (line.find("Established under name") != std::string::npos) {
                    established_.store(true);
                    platform::Logger::instance().info(kModule, line);
                } else {
                    platform::Logger::instance().warn(kModule, "avahi-publish: " + line);
                }
            },
            [this](const platform::ProcessStatus&) { established_.store(false); },
            errorOut);
        if (!ok) return false;
        backend_ = "avahi";
        platform::Logger::instance().info(kModule, "Advertising Cast receiver via avahi-daemon",
                                          {{"instance", ad.instanceName()},
                                           {"port", std::to_string(ad.port)}});
        return true;
    }

    DnsSdRecord record;
    record.instanceName = ad.instanceName();
    record.hostName = "titans-cast-" + ad.deviceId.substr(0, std::min<std::size_t>(ad.deviceId.size(), 12));
    record.port = ad.port;
    record.txt = ad.txt();
    if (ad.interfaceIpv4.empty() || !builtin_.setInterface(ad.interfaceIpv4)) {
        if (errorOut) *errorOut = "Built-in mDNS responder needs the interface's IPv4 address";
        return false;
    }
    if (!builtin_.start(record)) {
        if (errorOut) *errorOut = "Unable to start built-in mDNS responder on UDP 5353";
        return false;
    }
    backend_ = "builtin";
    established_.store(true);
    platform::Logger::instance().info(kModule, "Advertising Cast receiver via built-in mDNS responder",
                                      {{"instance", record.instanceName},
                                       {"address", ad.interfaceIpv4}});
    return true;
}

void CastAdvertiser::stop() noexcept {
    avahi_.stop();
    builtin_.stop();
    backend_.clear();
    established_.store(false);
}

bool CastAdvertiser::isRunning() const {
    if (backend_ == "avahi") return avahi_.isRunning();
    if (backend_ == "builtin") return builtin_.isRunning();
    return false;
}

std::string CastAdvertiser::backendName() const { return backend_; }
bool CastAdvertiser::established() const { return established_.load(); }

} // namespace titans::discovery
