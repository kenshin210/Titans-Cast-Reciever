#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace titans::platform {

struct NetworkInterface {
    std::string name;
    std::string ipv4Address;
    std::string ipv4Netmask;
    std::string ipv6Address;
    std::uint32_t interfaceIndex = 0;
    bool isUp = false;
    bool isRunning = false;
    bool isLoopback = false;
    bool isMulticast = false;
    bool isPointToPoint = false;
    bool isWireless = false;

    bool isUsableForCast() const noexcept;
    bool operator==(const NetworkInterface& other) const noexcept = default;
};

struct InterfaceChangeEvent {
    std::optional<NetworkInterface> previous;
    std::optional<NetworkInterface> current;
    bool ipChanged = false;
    bool linkLost = false;
    bool linkRestored = false;
};

class NetworkInterfaceProvider {
public:
    using ChangeCallback = std::function<void(const InterfaceChangeEvent&)>;

    NetworkInterfaceProvider() = default;

    std::vector<NetworkInterface> enumerate() const;
    std::optional<NetworkInterface> selectInterface(const std::string& preferredName = "auto") const;
    std::optional<NetworkInterface> findByName(const std::string& name) const;

    // Polls current interfaces against last tracked selection and invokes callback on changes.
    bool pollForChanges(const std::string& preferredName, const ChangeCallback& callback);
    void resetTrackedState();

    // Deterministic injection hook for unit tests.
    void setMockInterfaces(std::vector<NetworkInterface> interfaces);
    void clearMockInterfaces();

    static bool isVirtualInterfaceName(const std::string& name) noexcept;
    static std::string snapshotSignature(const std::vector<NetworkInterface>& interfaces);

private:
    static std::vector<NetworkInterface> enumerateSystemInterfaces();
    static bool detectWirelessInterface(const std::string& name);
    static int interfacePriorityScore(const NetworkInterface& iface) noexcept;

    mutable std::mutex mutex_;
    std::optional<std::vector<NetworkInterface>> mockInterfaces_;
    bool hasTrackedSnapshot_ = false;
    std::optional<NetworkInterface> lastSelected_;
};

} // namespace titans::platform
