#pragma once

#include "platform/network/SocketProvider.hpp"

#include <atomic>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace titans::discovery {

struct DnsSdRecord {
    std::string instanceName;              // one DNS label; '.' is replaced
    std::string serviceType = "_googlecast._tcp";
    std::string domain = "local";
    std::string hostName;                  // "titans-cast" or "titans-cast.local"
    std::uint16_t port = 8009;
    std::map<std::string, std::string> txt;

    [[nodiscard]] std::string encodeTxt() const;
};

// Minimal standalone mDNS / DNS-SD responder (RFC 6762/6763) for one service
// instance on one IPv4 interface. Used when avahi-daemon is not available.
// Answers PTR/SRV/TXT/A/ANY questions for the service, instance and host
// names, sends announcements on start and goodbyes on stop.
class DiscoveryService {
public:
    static constexpr std::uint16_t kTypeA = 1;
    static constexpr std::uint16_t kTypePtr = 12;
    static constexpr std::uint16_t kTypeTxt = 16;
    static constexpr std::uint16_t kTypeSrv = 33;
    static constexpr std::uint16_t kTypeAny = 255;

    DiscoveryService();
    ~DiscoveryService();

    bool start(const DnsSdRecord& record);
    void stop() noexcept;
    bool isRunning() const noexcept;
    bool setInterface(const std::string& ipv4Address);
    const DnsSdRecord& record() const noexcept;

    // Builds the reply to an incoming query, or nullopt if it asks about
    // nothing we own. legacyUnicast: the query came from a port other than
    // 5353 and needs a direct reply echoing its ID and questions.
    [[nodiscard]] std::optional<std::vector<std::uint8_t>>
    buildResponse(const std::vector<std::uint8_t>& query, bool legacyUnicast) const;

    // Unsolicited announcement of all records; goodbye=true sends TTL 0.
    [[nodiscard]] std::vector<std::uint8_t> buildAnnouncement(bool goodbye = false) const;

private:
    void responderLoop();
    void sendMulticast(const std::vector<std::uint8_t>& packet);

    DnsSdRecord record_;
    std::optional<platform::Socket> socket_;
    std::string interfaceAddress_;
    std::atomic_bool running_{false};
    std::thread responderThread_;
};

} // namespace titans::discovery
