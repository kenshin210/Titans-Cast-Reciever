#include "platform/network/SocketProvider.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace titans::platform {

namespace {

SocketError makeErrnoError(const std::string& context, int errCode = errno) {
    return SocketError{errCode, context + ": " + std::strerror(errCode)};
}

void setError(SocketError* out, const std::string& context, int errCode = errno) {
    if (out != nullptr) {
        *out = makeErrnoError(context, errCode);
    }
}

bool fillIpv4Sockaddr(const std::string& ip, std::uint16_t port, struct sockaddr_in& out) {
    std::memset(&out, 0, sizeof(out));
    out.sin_family = AF_INET;
    out.sin_port = htons(port);
    if (ip.empty() || ip == "0.0.0.0") {
        out.sin_addr.s_addr = htonl(INADDR_ANY);
        return true;
    }
    return ::inet_pton(AF_INET, ip.c_str(), &out.sin_addr) == 1;
}

Endpoint endpointFromSockaddr(const struct sockaddr_in& addr) {
    char buf[INET_ADDRSTRLEN]{};
    ::inet_ntop(AF_INET, &addr.sin_addr, buf, sizeof(buf));
    return Endpoint{std::string(buf), ntohs(addr.sin_port)};
}

} // namespace

std::string Endpoint::toString() const {
    return address + ":" + std::to_string(port);
}

Socket::Socket(int fd) noexcept : fd_(fd) {}

Socket::~Socket() {
    close();
}

Socket::Socket(Socket&& other) noexcept : fd_(other.fd_) {
    other.fd_ = -1;
}

Socket& Socket::operator=(Socket&& other) noexcept {
    if (this != &other) {
        close();
        fd_ = other.fd_;
        other.fd_ = -1;
    }
    return *this;
}

void Socket::close() noexcept {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

bool Socket::setNonBlocking(bool enabled, SocketError* err) {
    if (fd_ < 0) {
        setError(err, "setNonBlocking invalid fd", EBADF);
        return false;
    }
    int flags = ::fcntl(fd_, F_GETFL, 0);
    if (flags < 0) {
        setError(err, "fcntl(F_GETFL)");
        return false;
    }
    if (enabled) {
        flags |= O_NONBLOCK;
    } else {
        flags &= ~O_NONBLOCK;
    }
    if (::fcntl(fd_, F_SETFL, flags) < 0) {
        setError(err, "fcntl(F_SETFL)");
        return false;
    }
    return true;
}

bool Socket::setReuseAddrPort(bool enabled, SocketError* err) {
    if (fd_ < 0) {
        setError(err, "setReuseAddrPort invalid fd", EBADF);
        return false;
    }
    int opt = enabled ? 1 : 0;
    if (::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) < 0) {
        setError(err, "setsockopt(SO_REUSEADDR)");
        return false;
    }
#ifdef SO_REUSEPORT
    if (::setsockopt(fd_, SOL_SOCKET, SO_REUSEPORT, &opt, sizeof(opt)) < 0) {
        setError(err, "setsockopt(SO_REUSEPORT)");
        return false;
    }
#endif
    return true;
}

bool Socket::setNoDelay(bool enabled, SocketError* err) {
    if (fd_ < 0) {
        setError(err, "setNoDelay invalid fd", EBADF);
        return false;
    }
    int opt = enabled ? 1 : 0;
    if (::setsockopt(fd_, IPPROTO_TCP, TCP_NODELAY, &opt, sizeof(opt)) < 0) {
        setError(err, "setsockopt(TCP_NODELAY)");
        return false;
    }
    return true;
}

bool Socket::joinMulticastGroup(const std::string& groupIpv4, const std::string& interfaceIpv4, SocketError* err) {
    if (fd_ < 0) {
        setError(err, "joinMulticastGroup invalid fd", EBADF);
        return false;
    }
    struct ip_mreq mreq{};
    if (::inet_pton(AF_INET, groupIpv4.c_str(), &mreq.imr_multiaddr) != 1) {
        setError(err, "invalid multicast group address", EINVAL);
        return false;
    }
    if (interfaceIpv4.empty() || interfaceIpv4 == "0.0.0.0") {
        mreq.imr_interface.s_addr = htonl(INADDR_ANY);
    } else if (::inet_pton(AF_INET, interfaceIpv4.c_str(), &mreq.imr_interface) != 1) {
        setError(err, "invalid multicast interface address", EINVAL);
        return false;
    }
    if (::setsockopt(fd_, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) < 0) {
        setError(err, "setsockopt(IP_ADD_MEMBERSHIP)");
        return false;
    }
    return true;
}

bool Socket::leaveMulticastGroup(const std::string& groupIpv4, const std::string& interfaceIpv4, SocketError* err) {
    if (fd_ < 0) {
        setError(err, "leaveMulticastGroup invalid fd", EBADF);
        return false;
    }
    struct ip_mreq mreq{};
    if (::inet_pton(AF_INET, groupIpv4.c_str(), &mreq.imr_multiaddr) != 1) {
        setError(err, "invalid multicast group address", EINVAL);
        return false;
    }
    if (interfaceIpv4.empty() || interfaceIpv4 == "0.0.0.0") {
        mreq.imr_interface.s_addr = htonl(INADDR_ANY);
    } else if (::inet_pton(AF_INET, interfaceIpv4.c_str(), &mreq.imr_interface) != 1) {
        setError(err, "invalid multicast interface address", EINVAL);
        return false;
    }
    if (::setsockopt(fd_, IPPROTO_IP, IP_DROP_MEMBERSHIP, &mreq, sizeof(mreq)) < 0) {
        setError(err, "setsockopt(IP_DROP_MEMBERSHIP)");
        return false;
    }
    return true;
}

bool Socket::setMulticastInterface(const std::string& interfaceIpv4, SocketError* err) {
    if (fd_ < 0) {
        setError(err, "setMulticastInterface invalid fd", EBADF);
        return false;
    }
    struct in_addr addr{};
    if (interfaceIpv4.empty() || interfaceIpv4 == "0.0.0.0") {
        addr.s_addr = htonl(INADDR_ANY);
    } else if (::inet_pton(AF_INET, interfaceIpv4.c_str(), &addr) != 1) {
        setError(err, "invalid multicast interface address", EINVAL);
        return false;
    }
    if (::setsockopt(fd_, IPPROTO_IP, IP_MULTICAST_IF, &addr, sizeof(addr)) < 0) {
        setError(err, "setsockopt(IP_MULTICAST_IF)");
        return false;
    }
    return true;
}

bool Socket::setMulticastTtl(std::uint8_t ttl, SocketError* err) {
    if (fd_ < 0) {
        setError(err, "setMulticastTtl invalid fd", EBADF);
        return false;
    }
    unsigned char val = ttl;
    if (::setsockopt(fd_, IPPROTO_IP, IP_MULTICAST_TTL, &val, sizeof(val)) < 0) {
        setError(err, "setsockopt(IP_MULTICAST_TTL)");
        return false;
    }
    return true;
}

bool Socket::setMulticastLoopback(bool enabled, SocketError* err) {
    if (fd_ < 0) {
        setError(err, "setMulticastLoopback invalid fd", EBADF);
        return false;
    }
    unsigned char val = enabled ? 1 : 0;
    if (::setsockopt(fd_, IPPROTO_IP, IP_MULTICAST_LOOP, &val, sizeof(val)) < 0) {
        setError(err, "setsockopt(IP_MULTICAST_LOOP)");
        return false;
    }
    return true;
}

std::optional<Socket> Socket::accept(Endpoint* peerOut, bool* wouldBlockOut, SocketError* err) {
    if (wouldBlockOut != nullptr) {
        *wouldBlockOut = false;
    }
    if (fd_ < 0) {
        setError(err, "accept invalid fd", EBADF);
        return std::nullopt;
    }
    struct sockaddr_in peerAddr{};
    socklen_t len = sizeof(peerAddr);
    const int clientFd = ::accept4(fd_, reinterpret_cast<struct sockaddr*>(&peerAddr), &len, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (clientFd < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            if (wouldBlockOut != nullptr) {
                *wouldBlockOut = true;
            }
            return std::nullopt;
        }
        setError(err, "accept4");
        return std::nullopt;
    }
    if (peerOut != nullptr) {
        *peerOut = endpointFromSockaddr(peerAddr);
    }
    return Socket(clientFd);
}

IoResult Socket::send(const std::uint8_t* data, std::size_t size) {
    IoResult res;
    if (fd_ < 0) {
        res.error = makeErrnoError("send invalid fd", EBADF);
        return res;
    }
    const ssize_t n = ::send(fd_, data, size, MSG_NOSIGNAL);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            res.wouldBlock = true;
            return res;
        }
        res.error = makeErrnoError("send");
        return res;
    }
    res.bytes = static_cast<std::size_t>(n);
    return res;
}

IoResult Socket::recv(std::uint8_t* buffer, std::size_t capacity) {
    IoResult res;
    if (fd_ < 0) {
        res.error = makeErrnoError("recv invalid fd", EBADF);
        return res;
    }
    const ssize_t n = ::recv(fd_, buffer, capacity, 0);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            res.wouldBlock = true;
            return res;
        }
        res.error = makeErrnoError("recv");
        return res;
    }
    if (n == 0) {
        res.peerClosed = true;
        return res;
    }
    res.bytes = static_cast<std::size_t>(n);
    return res;
}

IoResult Socket::sendTo(const std::uint8_t* data, std::size_t size, const Endpoint& destination) {
    IoResult res;
    if (fd_ < 0) {
        res.error = makeErrnoError("sendTo invalid fd", EBADF);
        return res;
    }
    struct sockaddr_in addr{};
    if (!fillIpv4Sockaddr(destination.address, destination.port, addr)) {
        res.error = makeErrnoError("invalid destination IPv4", EINVAL);
        return res;
    }
    const ssize_t n = ::sendto(fd_, data, size, MSG_NOSIGNAL, reinterpret_cast<const struct sockaddr*>(&addr), sizeof(addr));
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            res.wouldBlock = true;
            return res;
        }
        res.error = makeErrnoError("sendto");
        return res;
    }
    res.bytes = static_cast<std::size_t>(n);
    return res;
}

DatagramResult Socket::recvFrom(std::size_t maxBytes) {
    DatagramResult res;
    if (fd_ < 0) {
        res.error = makeErrnoError("recvFrom invalid fd", EBADF);
        return res;
    }
    res.data.resize(maxBytes);
    struct sockaddr_in senderAddr{};
    socklen_t addrLen = sizeof(senderAddr);
    const ssize_t n = ::recvfrom(fd_, res.data.data(), res.data.size(), 0,
                                 reinterpret_cast<struct sockaddr*>(&senderAddr), &addrLen);
    if (n < 0) {
        res.data.clear();
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            res.wouldBlock = true;
            return res;
        }
        res.error = makeErrnoError("recvfrom");
        return res;
    }
    res.data.resize(static_cast<std::size_t>(n));
    res.sender = endpointFromSockaddr(senderAddr);
    return res;
}

bool Socket::waitReadable(int timeoutMs, SocketError* err) const {
    if (fd_ < 0) {
        setError(err, "waitReadable invalid fd", EBADF);
        return false;
    }
    struct pollfd pfd{};
    pfd.fd = fd_;
    pfd.events = POLLIN;
    const int rc = ::poll(&pfd, 1, timeoutMs);
    if (rc < 0) {
        if (errno != EINTR) {
            setError(err, "poll(POLLIN)");
        }
        return false;
    }
    return rc > 0 && ((pfd.revents & (POLLIN | POLLHUP | POLLERR)) != 0);
}

bool Socket::waitWritable(int timeoutMs, SocketError* err) const {
    if (fd_ < 0) {
        setError(err, "waitWritable invalid fd", EBADF);
        return false;
    }
    struct pollfd pfd{};
    pfd.fd = fd_;
    pfd.events = POLLOUT;
    const int rc = ::poll(&pfd, 1, timeoutMs);
    if (rc < 0) {
        if (errno != EINTR) {
            setError(err, "poll(POLLOUT)");
        }
        return false;
    }
    return rc > 0 && ((pfd.revents & (POLLOUT | POLLERR)) != 0);
}

std::optional<Endpoint> Socket::localEndpoint() const {
    if (fd_ < 0) {
        return std::nullopt;
    }
    struct sockaddr_in addr{};
    socklen_t len = sizeof(addr);
    if (::getsockname(fd_, reinterpret_cast<struct sockaddr*>(&addr), &len) != 0) {
        return std::nullopt;
    }
    return endpointFromSockaddr(addr);
}

std::optional<Endpoint> Socket::peerEndpoint() const {
    if (fd_ < 0) {
        return std::nullopt;
    }
    struct sockaddr_in addr{};
    socklen_t len = sizeof(addr);
    if (::getpeername(fd_, reinterpret_cast<struct sockaddr*>(&addr), &len) != 0) {
        return std::nullopt;
    }
    return endpointFromSockaddr(addr);
}

std::optional<Socket> SocketProvider::createTcpListener(const std::string& bindIpv4,
                                                        std::uint16_t port,
                                                        int backlog,
                                                        bool nonBlocking,
                                                        SocketError* err) {
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        setError(err, "socket(AF_INET, SOCK_STREAM)");
        return std::nullopt;
    }
    Socket sock(fd);
    if (!sock.setReuseAddrPort(true, err)) {
        return std::nullopt;
    }
    if (nonBlocking && !sock.setNonBlocking(true, err)) {
        return std::nullopt;
    }

    struct sockaddr_in addr{};
    if (!fillIpv4Sockaddr(bindIpv4, port, addr)) {
        setError(err, "invalid bind IPv4", EINVAL);
        return std::nullopt;
    }
    if (::bind(sock.nativeHandle(), reinterpret_cast<const struct sockaddr*>(&addr), sizeof(addr)) < 0) {
        setError(err, "bind(TCP)");
        return std::nullopt;
    }
    if (::listen(sock.nativeHandle(), backlog) < 0) {
        setError(err, "listen(TCP)");
        return std::nullopt;
    }
    return sock;
}

std::optional<Socket> SocketProvider::createTcpClient(const std::string& remoteIpv4,
                                                      std::uint16_t port,
                                                      int connectTimeoutMs,
                                                      bool nonBlocking,
                                                      SocketError* err) {
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        setError(err, "socket(AF_INET, SOCK_STREAM)");
        return std::nullopt;
    }
    Socket sock(fd);
    if (!sock.setNonBlocking(true, err)) {
        return std::nullopt;
    }

    struct sockaddr_in addr{};
    if (!fillIpv4Sockaddr(remoteIpv4, port, addr)) {
        setError(err, "invalid remote IPv4", EINVAL);
        return std::nullopt;
    }

    const int rc = ::connect(sock.nativeHandle(), reinterpret_cast<const struct sockaddr*>(&addr), sizeof(addr));
    if (rc < 0 && errno != EINPROGRESS) {
        setError(err, "connect(TCP)");
        return std::nullopt;
    }
    if (rc < 0) {
        if (!sock.waitWritable(connectTimeoutMs, err)) {
            if (err != nullptr && err->code == 0) {
                setError(err, "connect(TCP) timed out", ETIMEDOUT);
            }
            return std::nullopt;
        }
        int soError = 0;
        socklen_t len = sizeof(soError);
        if (::getsockopt(sock.nativeHandle(), SOL_SOCKET, SO_ERROR, &soError, &len) < 0 || soError != 0) {
            setError(err, "connect(TCP) failed", soError != 0 ? soError : errno);
            return std::nullopt;
        }
    }

    if (!nonBlocking && !sock.setNonBlocking(false, err)) {
        return std::nullopt;
    }
    return sock;
}

std::optional<Socket> SocketProvider::createUdpSocket(const std::string& bindIpv4,
                                                      std::uint16_t port,
                                                      bool reusePort,
                                                      bool nonBlocking,
                                                      SocketError* err) {
    const int fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        setError(err, "socket(AF_INET, SOCK_DGRAM)");
        return std::nullopt;
    }
    Socket sock(fd);
    if (reusePort && !sock.setReuseAddrPort(true, err)) {
        return std::nullopt;
    }
    if (nonBlocking && !sock.setNonBlocking(true, err)) {
        return std::nullopt;
    }

    struct sockaddr_in addr{};
    if (!fillIpv4Sockaddr(bindIpv4, port, addr)) {
        setError(err, "invalid bind IPv4", EINVAL);
        return std::nullopt;
    }
    if (::bind(sock.nativeHandle(), reinterpret_cast<const struct sockaddr*>(&addr), sizeof(addr)) < 0) {
        setError(err, "bind(UDP)");
        return std::nullopt;
    }
    return sock;
}

bool SocketProvider::isValidIpv4(const std::string& address) noexcept {
    struct in_addr addr{};
    return ::inet_pton(AF_INET, address.c_str(), &addr) == 1;
}

bool SocketProvider::isValidIpv6(const std::string& address) noexcept {
    struct in6_addr addr{};
    return ::inet_pton(AF_INET6, address.c_str(), &addr) == 1;
}

} // namespace titans::platform
