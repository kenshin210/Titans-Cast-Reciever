#pragma once

#include "discovery/DiscoveryService.hpp"
#include "platform/process/ProcessManager.hpp"

#include <atomic>
#include <cstdint>
#include <map>
#include <string>

namespace titans::discovery {

// What Titans tells the network about the receiver: the `_googlecast._tcp`
// service with the same TXT keys Open Screen's receiver publishes
// (cast/common/public/receiver_info.h).
struct CastAdvertisement {
    std::string friendlyName = "Titans Cast";      // fn: shown in Chrome's menu
    std::string modelName = "Titans Cast Receiver"; // md
    std::string deviceId;                           // id: stable unique id
    std::uint16_t port = 8009;                      // TLS Cast channel port
    std::string interfaceIpv4;                      // address to advertise (builtin only)
    std::uint64_t capabilities = 0x5;               // ca: video out | audio out
    int protocolVersion = 2;                        // ve
    int status = 0;                                 // st: 0 idle

    [[nodiscard]] std::string instanceName() const; // "<model>-<id>", max 63 chars
    [[nodiscard]] std::map<std::string, std::string> txt() const;
};

// Publishes the Cast service over mDNS. Prefers avahi-daemon (via
// avahi-publish, supervised) because it coexists with the system's mDNS
// stack and handles name conflicts; falls back to Titans' own responder.
class CastAdvertiser {
public:
    enum class Mode { Auto, Avahi, Builtin };

    CastAdvertiser() = default;
    ~CastAdvertiser();
    CastAdvertiser(const CastAdvertiser&) = delete;
    CastAdvertiser& operator=(const CastAdvertiser&) = delete;

    bool start(const CastAdvertisement& ad, Mode mode = Mode::Auto,
               std::string* errorOut = nullptr);
    void stop() noexcept;

    [[nodiscard]] bool isRunning() const;
    [[nodiscard]] std::string backendName() const; // "avahi", "builtin" or ""
    [[nodiscard]] bool established() const;        // avahi confirmed the name

    // avahi-publish is installed and avahi-daemon's socket exists.
    [[nodiscard]] static bool avahiAvailable();
    // avahi-publish argv (without the program) for an advertisement.
    [[nodiscard]] static std::vector<std::string> avahiArguments(const CastAdvertisement& ad);

private:
    platform::ProcessManager avahi_;
    DiscoveryService builtin_;
    std::string backend_;
    std::atomic_bool established_{false};
};

} // namespace titans::discovery
