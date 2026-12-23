#include "security/SecurityPolicy.hpp"

#include <arpa/inet.h>
#include <cstring>
#include <unordered_map>

namespace titans::security {

namespace {

bool parseIpv4(std::string_view address, std::uint32_t& out) noexcept {
    std::string text(address);
    struct in_addr addr {};
    if (inet_pton(AF_INET, text.c_str(), &addr) != 1) return false;
    out = ntohl(addr.s_addr);
    return true;
}

} // namespace

SecurityPolicy::SecurityPolicy(SecurityLimits limits) : limits_(limits) {}

bool SecurityPolicy::isPrivateIpv4(std::string_view address) noexcept {
    std::uint32_t ip = 0;
    if (!parseIpv4(address, ip)) return false;
    const std::uint32_t b1 = (ip >> 24) & 0xff;
    const std::uint32_t b2 = (ip >> 16) & 0xff;
    return (b1 == 10) ||
           (b1 == 172 && b2 >= 16 && b2 <= 31) ||
           (b1 == 192 && b2 == 168);
}

bool SecurityPolicy::isLanAddress(std::string_view address) noexcept {
    std::uint32_t ip = 0;
    if (!parseIpv4(address, ip)) return false;
    const std::uint32_t b1 = (ip >> 24) & 0xff;
    const std::uint32_t b2 = (ip >> 16) & 0xff;
    if (b1 == 127) return true;
    if (b1 == 169 && b2 == 254) return true;
    if (isPrivateIpv4(address)) return true;
    return cidrContains("224.0.0.0/4", address);
}

bool SecurityPolicy::cidrContains(std::string_view cidr, std::string_view address) noexcept {
    const std::size_t slash = cidr.find('/');
    if (slash == std::string_view::npos) return false;
    std::string_view networkText = cidr.substr(0, slash);
    std::string_view prefixText = cidr.substr(slash + 1);
    unsigned prefix = 0;
    for (char c : prefixText) {
        if (c < '0' || c > '9') return false;
        prefix = prefix * 10u + static_cast<unsigned>(c - '0');
    }
    if (prefix > 32) return false;
    std::uint32_t network = 0;
    std::uint32_t ip = 0;
    if (!parseIpv4(networkText, network) || !parseIpv4(address, ip)) return false;
    const std::uint32_t mask = prefix == 0 ? 0u : (0xffffffffu << (32u - prefix));
    return (network & mask) == (ip & mask);
}

bool SecurityPolicy::isAllowedAddress(std::string_view address) const noexcept {
    if (!isLanAddress(address)) return false;
    std::uint32_t ip = 0;
    if (!parseIpv4(address, ip)) return false;
    if ((ip >> 24) == 127u) return limits_.allowLoopback;
    return true;
}

bool SecurityPolicy::allowConnection(std::string_view address) {
    if (!isAllowedAddress(address) || connections_.size() >= limits_.maxConnections) return false;
    return connections_.insert(std::string(address)).second;
}

void SecurityPolicy::releaseConnection(std::string_view address) noexcept {
    connections_.erase(std::string(address));
}

bool SecurityPolicy::registerSession(std::string_view senderId) {
    if (senderId.empty()) return false;
    std::string id(senderId);
    const std::size_t senderCount = sessions_[id];
    if (senderCount >= limits_.maxSessionsPerSender) return false;
    ++sessions_[id];
    return true;
}

void SecurityPolicy::releaseSession(std::string_view senderId) noexcept {
    auto it = sessions_.find(std::string(senderId));
    if (it == sessions_.end()) return;
    if (--it->second == 0) sessions_.erase(it);
}

bool SecurityPolicy::canTakeOver(std::string_view senderId) const noexcept {
    return !senderId.empty();
}

std::size_t SecurityPolicy::activeConnectionCount() const noexcept {
    return connections_.size();
}

std::size_t SecurityPolicy::activeSessionCount() const noexcept {
    std::size_t count = 0;
    for (const auto& [sender, sessions] : sessions_) count += sessions;
    return count;
}

} // namespace titans::security
