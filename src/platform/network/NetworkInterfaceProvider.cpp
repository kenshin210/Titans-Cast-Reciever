#include "platform/network/NetworkInterfaceProvider.hpp"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace titans::platform {

bool NetworkInterface::isUsableForCast() const noexcept {
    return isUp && isRunning && !isLoopback && !isPointToPoint && isMulticast && !ipv4Address.empty();
}

std::vector<NetworkInterface> NetworkInterfaceProvider::enumerate() const {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (mockInterfaces_.has_value()) {
            return *mockInterfaces_;
        }
    }
    return enumerateSystemInterfaces();
}

std::optional<NetworkInterface> NetworkInterfaceProvider::findByName(const std::string& name) const {
    if (name.empty()) {
        return std::nullopt;
    }
    const auto list = enumerate();
    for (const auto& iface : list) {
        if (iface.name == name) {
            return iface;
        }
    }
    return std::nullopt;
}

std::optional<NetworkInterface> NetworkInterfaceProvider::selectInterface(const std::string& preferredName) const {
    const auto list = enumerate();

    if (!preferredName.empty() && preferredName != "auto") {
        if (preferredName == "lo") {
            return std::nullopt;
        }
        for (const auto& iface : list) {
            if (iface.name == preferredName) {
                if (iface.isUsableForCast()) {
                    return iface;
                }
                return std::nullopt;
            }
        }
        return std::nullopt;
    }

    std::vector<NetworkInterface> candidates;
    for (const auto& iface : list) {
        if (iface.isUsableForCast()) {
            candidates.push_back(iface);
        }
    }
    if (candidates.empty()) {
        return std::nullopt;
    }

    std::sort(candidates.begin(), candidates.end(), [](const NetworkInterface& a, const NetworkInterface& b) {
        const int scoreA = interfacePriorityScore(a);
        const int scoreB = interfacePriorityScore(b);
        if (scoreA != scoreB) {
            return scoreA > scoreB;
        }
        return a.name < b.name;
    });

    return candidates.front();
}

bool NetworkInterfaceProvider::pollForChanges(const std::string& preferredName, const ChangeCallback& callback) {
    const auto current = selectInterface(preferredName);
    InterfaceChangeEvent event;
    bool changed = false;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!hasTrackedSnapshot_) {
            hasTrackedSnapshot_ = true;
            lastSelected_ = current;
            return false;
        }
        if (lastSelected_ != current) {
            changed = true;
            event.previous = lastSelected_;
            event.current = current;
            event.linkLost = lastSelected_.has_value() && !current.has_value();
            event.linkRestored = !lastSelected_.has_value() && current.has_value();
            if (lastSelected_.has_value() && current.has_value()) {
                event.ipChanged = (lastSelected_->ipv4Address != current->ipv4Address) ||
                                  (lastSelected_->name != current->name);
            }
            lastSelected_ = current;
        }
    }

    if (changed && callback) {
        callback(event);
    }
    return changed;
}

void NetworkInterfaceProvider::resetTrackedState() {
    std::lock_guard<std::mutex> lock(mutex_);
    hasTrackedSnapshot_ = false;
    lastSelected_.reset();
}

void NetworkInterfaceProvider::setMockInterfaces(std::vector<NetworkInterface> interfaces) {
    std::lock_guard<std::mutex> lock(mutex_);
    mockInterfaces_ = std::move(interfaces);
}

void NetworkInterfaceProvider::clearMockInterfaces() {
    std::lock_guard<std::mutex> lock(mutex_);
    mockInterfaces_.reset();
}

bool NetworkInterfaceProvider::isVirtualInterfaceName(const std::string& name) noexcept {
    static constexpr const char* kVirtualPrefixes[] = {
        "docker", "br-", "virbr", "veth", "tun", "tap", "wg", "tailscale", "zt", "vmnet", "vboxnet", "cni", "flannel"
    };
    for (const char* prefix : kVirtualPrefixes) {
        const std::size_t len = std::strlen(prefix);
        if (name.size() >= len && name.compare(0, len, prefix) == 0) {
            return true;
        }
    }
    return false;
}

std::string NetworkInterfaceProvider::snapshotSignature(const std::vector<NetworkInterface>& interfaces) {
    std::ostringstream oss;
    for (const auto& iface : interfaces) {
        oss << iface.name << "|" << iface.ipv4Address << "|" << iface.ipv6Address << "|"
            << (iface.isUp ? '1' : '0') << (iface.isRunning ? '1' : '0')
            << (iface.isLoopback ? '1' : '0') << (iface.isMulticast ? '1' : '0') << ";";
    }
    return oss.str();
}

int NetworkInterfaceProvider::interfacePriorityScore(const NetworkInterface& iface) noexcept {
    int score = 100;
    if (isVirtualInterfaceName(iface.name)) {
        score -= 60;
    }
    // Prefer wired Ethernet slightly over Wi-Fi when both are active on LAN.
    if (!iface.isWireless) {
        score += 15;
    }
    // Prefer RFC1918 private LAN addresses over 169.254 link-local.
    if (iface.ipv4Address.rfind("169.254.", 0) == 0) {
        score -= 30;
    }
    return score;
}

bool NetworkInterfaceProvider::detectWirelessInterface(const std::string& name) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path wirelessDir = fs::path("/sys/class/net") / name / "wireless";
    if (fs::exists(wirelessDir, ec)) {
        return true;
    }
    const fs::path ueventPath = fs::path("/sys/class/net") / name / "uevent";
    std::ifstream in(ueventPath);
    std::string line;
    while (std::getline(in, line)) {
        if (line.find("DEVTYPE=wlan") != std::string::npos) {
            return true;
        }
    }
    return name.rfind("wl", 0) == 0;
}

std::vector<NetworkInterface> NetworkInterfaceProvider::enumerateSystemInterfaces() {
    struct ifaddrs* ifaddr = nullptr;
    if (::getifaddrs(&ifaddr) != 0 || ifaddr == nullptr) {
        return {};
    }

    std::map<std::string, NetworkInterface> byName;

    for (struct ifaddrs* ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next) {
        if (ifa->ifa_name == nullptr) {
            continue;
        }
        const std::string name(ifa->ifa_name);
        auto& entry = byName[name];
        if (entry.name.empty()) {
            entry.name = name;
            entry.interfaceIndex = ::if_nametoindex(ifa->ifa_name);
            entry.isUp = (ifa->ifa_flags & IFF_UP) != 0;
            entry.isRunning = (ifa->ifa_flags & IFF_RUNNING) != 0;
            entry.isLoopback = (ifa->ifa_flags & IFF_LOOPBACK) != 0;
            entry.isMulticast = (ifa->ifa_flags & IFF_MULTICAST) != 0;
            entry.isPointToPoint = (ifa->ifa_flags & IFF_POINTOPOINT) != 0;
            entry.isWireless = detectWirelessInterface(name);
        }

        if (ifa->ifa_addr == nullptr) {
            continue;
        }

        if (ifa->ifa_addr->sa_family == AF_INET && entry.ipv4Address.empty()) {
            char buf[INET_ADDRSTRLEN]{};
            const auto* sin = reinterpret_cast<const struct sockaddr_in*>(ifa->ifa_addr);
            if (::inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf)) != nullptr) {
                entry.ipv4Address = buf;
            }
            if (ifa->ifa_netmask != nullptr && ifa->ifa_netmask->sa_family == AF_INET) {
                char maskBuf[INET_ADDRSTRLEN]{};
                const auto* maskSin = reinterpret_cast<const struct sockaddr_in*>(ifa->ifa_netmask);
                if (::inet_ntop(AF_INET, &maskSin->sin_addr, maskBuf, sizeof(maskBuf)) != nullptr) {
                    entry.ipv4Netmask = maskBuf;
                }
            }
        } else if (ifa->ifa_addr->sa_family == AF_INET6 && entry.ipv6Address.empty()) {
            char buf[INET6_ADDRSTRLEN]{};
            const auto* sin6 = reinterpret_cast<const struct sockaddr_in6*>(ifa->ifa_addr);
            if (::inet_ntop(AF_INET6, &sin6->sin6_addr, buf, sizeof(buf)) != nullptr) {
                entry.ipv6Address = buf;
            }
        }
    }

    ::freeifaddrs(ifaddr);

    std::vector<NetworkInterface> result;
    result.reserve(byName.size());
    for (auto& [_, iface] : byName) {
        result.push_back(std::move(iface));
    }
    return result;
}

} // namespace titans::platform
