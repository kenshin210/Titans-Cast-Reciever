#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace titans::platform {

struct Endpoint {
    std::string address;
    std::uint16_t port = 0;

    bool operator==(const Endpoint& other) const noexcept = default;
    std::string toString() const;
};

struct SocketError {
    int code = 0;
    std::string message;
};

struct IoResult {
    std::size_t bytes = 0;
    bool wouldBlock = false;
    bool peerClosed = false;
    std::optional<SocketError> error;

    bool ok() const noexcept { return !error.has_value(); }
};

struct DatagramResult {
    std::vector<std::uint8_t> data;
    Endpoint sender;
    bool wouldBlock = false;
    std::optional<SocketError> error;

    bool ok() const noexcept { return !error.has_value(); }
};

class Socket {
public:
    Socket() noexcept = default;
    explicit Socket(int fd) noexcept;
    ~Socket();

    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;

    Socket(Socket&& other) noexcept;
    Socket& operator=(Socket&& other) noexcept;

    bool isValid() const noexcept { return fd_ >= 0; }
    int nativeHandle() const noexcept { return fd_; }
    void close() noexcept;

    bool setNonBlocking(bool enabled, SocketError* err = nullptr);
    bool setReuseAddrPort(bool enabled, SocketError* err = nullptr);
    bool setNoDelay(bool enabled, SocketError* err = nullptr);

    bool joinMulticastGroup(const std::string& groupIpv4,
                            const std::string& interfaceIpv4 = "0.0.0.0",
                            SocketError* err = nullptr);
    bool leaveMulticastGroup(const std::string& groupIpv4,
                             const std::string& interfaceIpv4 = "0.0.0.0",
                             SocketError* err = nullptr);
    bool setMulticastInterface(const std::string& interfaceIpv4, SocketError* err = nullptr);
    bool setMulticastTtl(std::uint8_t ttl, SocketError* err = nullptr);
    bool setMulticastLoopback(bool enabled, SocketError* err = nullptr);

    std::optional<Socket> accept(Endpoint* peerOut = nullptr, bool* wouldBlockOut = nullptr, SocketError* err = nullptr);

    IoResult send(const std::uint8_t* data, std::size_t size);
    IoResult recv(std::uint8_t* buffer, std::size_t capacity);
    IoResult sendTo(const std::uint8_t* data, std::size_t size, const Endpoint& destination);
    DatagramResult recvFrom(std::size_t maxBytes = 65535);

    bool waitReadable(int timeoutMs, SocketError* err = nullptr) const;
    bool waitWritable(int timeoutMs, SocketError* err = nullptr) const;

    std::optional<Endpoint> localEndpoint() const;
    std::optional<Endpoint> peerEndpoint() const;

private:
    int fd_ = -1;
};

class SocketProvider {
public:
    static std::optional<Socket> createTcpListener(const std::string& bindIpv4,
                                                   std::uint16_t port,
                                                   int backlog = 16,
                                                   bool nonBlocking = true,
                                                   SocketError* err = nullptr);

    static std::optional<Socket> createTcpClient(const std::string& remoteIpv4,
                                                 std::uint16_t port,
                                                 int connectTimeoutMs = 3000,
                                                 bool nonBlocking = true,
                                                 SocketError* err = nullptr);

    static std::optional<Socket> createUdpSocket(const std::string& bindIpv4,
                                                 std::uint16_t port,
                                                 bool reusePort = true,
                                                 bool nonBlocking = true,
                                                 SocketError* err = nullptr);

    static bool isValidIpv4(const std::string& address) noexcept;
    static bool isValidIpv6(const std::string& address) noexcept;
};

} // namespace titans::platform
