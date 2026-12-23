#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>

namespace titans::security {

struct SecurityLimits {
    std::size_t maxConnections = 16;
    std::size_t maxSessionsPerSender = 2;
    bool allowLoopback = false;
};

class SecurityPolicy {
public:
    explicit SecurityPolicy(SecurityLimits limits = {});

    static bool isPrivateIpv4(std::string_view address) noexcept;
    static bool isLanAddress(std::string_view address) noexcept;
    static bool cidrContains(std::string_view cidr, std::string_view address) noexcept;
    bool isAllowedAddress(std::string_view address) const noexcept;
    bool allowConnection(std::string_view address);
    void releaseConnection(std::string_view address) noexcept;
    bool registerSession(std::string_view senderId);
    void releaseSession(std::string_view senderId) noexcept;
    bool canTakeOver(std::string_view senderId) const noexcept;
    std::size_t activeConnectionCount() const noexcept;
    std::size_t activeSessionCount() const noexcept;

private:
    SecurityLimits limits_;
    std::set<std::string> connections_;
    std::unordered_map<std::string, std::size_t> sessions_;
};

} // namespace titans::security
