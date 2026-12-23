#include "integration/IpcServer.hpp"

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace titans::integration {

IpcServer::IpcServer(std::string socketPath)
    : socketPath_(std::move(socketPath)) {}

IpcServer::~IpcServer() { stop(); }

bool IpcServer::start(StatusCallback status, StartCallback start,
                      StopCallback stop, std::string* errorOut) {
    status_ = std::move(status);
    start_ = std::move(start);
    stop_ = std::move(stop);
    ::unlink(socketPath_.c_str());

    fd_ = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd_ < 0) {
        if (errorOut) *errorOut = "Unable to create Unix IPC socket";
        return false;
    }
    struct sockaddr_un address {};
    address.sun_family = AF_UNIX;
    if (socketPath_.size() >= sizeof(address.sun_path)) {
        if (errorOut) *errorOut = "Unix IPC socket path is too long";
        ::close(fd_);
        fd_ = -1;
        return false;
    }
    std::memcpy(address.sun_path, socketPath_.c_str(), socketPath_.size() + 1);
    if (::bind(fd_, reinterpret_cast<struct sockaddr*>(&address), sizeof(address)) != 0 ||
        ::listen(fd_, 16) != 0) {
        if (errorOut) *errorOut = "Unable to bind/listen on Unix IPC socket";
        ::close(fd_);
        fd_ = -1;
        return false;
    }
    ::chmod(socketPath_.c_str(), 0600);
    int flags = ::fcntl(fd_, F_GETFL, 0);
    ::fcntl(fd_, F_SETFL, flags | O_NONBLOCK);
    running_.store(true);
    thread_ = std::thread(&IpcServer::loop, this);
    return true;
}

void IpcServer::stop() noexcept {
    if (!running_) return;
    running_.store(false);
    if (thread_.joinable()) thread_.join();
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    ::unlink(socketPath_.c_str());
}

bool IpcServer::isRunning() const noexcept { return running_; }

util::Json IpcServer::handleRequest(const util::Json& request) {
    util::Json response = util::Json::object();
    std::string command =
        request.contains("command") ? request.at("command").asString() : "status";
    if (command == "status") {
        response["ok"] = true;
        response["status"] = status_ ? status_() : util::Json::object();
    } else if (command == "start") {
        bool started = start_ ? start_() : false;
        response["ok"] = started;
        if (!started) response["error"] = "Unable to start receiver";
    } else if (command == "stop") {
        if (stop_) stop_();
        response["ok"] = true;
    } else {
        response["ok"] = false;
        response["error"] = "Unknown command";
    }
    return response;
}

void IpcServer::loop() {
    while (running_) {
        struct pollfd pollfd {};
        pollfd.fd = fd_;
        pollfd.events = POLLIN;
        if (::poll(&pollfd, 1, 100) <= 0) continue;
        // CLOEXEC: child processes (cast_receiver, avahi-publish) forked while
        // a request is in flight must not inherit the client connection, or
        // the client never sees EOF.
        int client = ::accept4(fd_, nullptr, nullptr, SOCK_CLOEXEC);
        if (client < 0) continue;
        char buffer[4096]{};
        ssize_t received = ::recv(client, buffer, sizeof(buffer) - 1, 0);
        if (received > 0) {
            std::string error;
            auto request = util::Json::tryParse(
                std::string_view(buffer, static_cast<std::size_t>(received)), &error);
            util::Json response = request
                                      ? handleRequest(*request)
                                      : util::Json::object();
            if (!request) {
                response["ok"] = false;
                response["error"] = "Invalid JSON";
            }
            std::string data = response.dump();
            ::send(client, data.data(), data.size(), MSG_NOSIGNAL);
        }
        ::close(client);
    }
}

} // namespace titans::integration
