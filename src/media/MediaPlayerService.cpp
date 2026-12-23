#include "media/MediaPlayerService.hpp"

#include "platform/logging/Logger.hpp"

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <utility>

namespace titans::media {

namespace {

constexpr const char* kModule = "media";
constexpr std::size_t kMaxLine = 1 << 20;

bool socketPathFits(const std::string& path) {
    return !path.empty() && path.size() < sizeof(sockaddr_un::sun_path);
}

sockaddr_un makeAddress(const std::string& path) {
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
    return addr;
}

// True when something is already listening on `path`.
bool socketInUse(const std::string& path) {
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    sockaddr_un addr = makeAddress(path);
    const bool inUse = ::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0;
    ::close(fd);
    return inUse;
}

} // namespace

MediaPlayerService::MediaPlayerService()
    : MediaPlayerService([](const MediaPlayerOptions& options, MpvPlayer::EventHandler onEvent) {
          return std::unique_ptr<PlayerBackend>(new MpvPlayer(options.mpv, std::move(onEvent)));
      }) {}

MediaPlayerService::MediaPlayerService(BackendFactory factory) : factory_(std::move(factory)) {}

MediaPlayerService::~MediaPlayerService() { stop(); }

std::string MediaPlayerService::socketPath() const { return options_.socketPath; }

bool MediaPlayerService::start(const MediaPlayerOptions& options, std::string* errorOut) {
    if (running_) return true;
    options_ = options;
    if (!socketPathFits(options_.socketPath)) {
        if (errorOut) *errorOut = "invalid media socket path: " + options_.socketPath;
        return false;
    }
    if (socketInUse(options_.socketPath)) {
        if (errorOut) *errorOut = "media socket already in use: " + options_.socketPath;
        return false;
    }
    ::unlink(options_.socketPath.c_str());

    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un addr = makeAddress(options_.socketPath);
    const mode_t oldMask = ::umask(0077);  // socket created 0600
    const bool bound = fd >= 0 && ::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0;
    ::umask(oldMask);
    if (!bound || ::listen(fd, 2) != 0 || ::pipe2(wakePipe_, O_CLOEXEC | O_NONBLOCK) != 0) {
        if (errorOut) *errorOut = "cannot listen on " + options_.socketPath + ": " + std::strerror(errno);
        if (fd >= 0) ::close(fd);
        ::unlink(options_.socketPath.c_str());
        return false;
    }
    listenFd_ = fd;

    player_ = factory_(options_, [this](PlayerEvent event, const std::string& detail) {
        worker_.post([this, event, detail] {
            session_->onPlayerEvent(event, detail);
            refreshStatus();
        });
    });
    session_ = std::make_unique<CastMediaSession>(
        *player_, [this](const std::string& destination, const std::string& data) {
            sendToRelay(destination, data);
        });
    worker_.start();
    worker_.post([this] { refreshStatus(); });
    running_ = true;
    io_ = std::thread(&MediaPlayerService::ioLoop, this);
    platform::Logger::instance().info(kModule, "Default Media Receiver ready",
                                      {{"socket", options_.socketPath}});
    return true;
}

void MediaPlayerService::stop() noexcept {
    if (!running_.exchange(false)) return;
    const char wake = 1;
    [[maybe_unused]] const ssize_t ignored = ::write(wakePipe_[1], &wake, 1);
    if (io_.joinable()) io_.join();
    worker_.stop();
    // The worker is stopped, so the session can be used from this thread.
    session_->onStop();
    {
        std::lock_guard<std::mutex> lock(clientMutex_);
        if (clientFd_ >= 0) ::close(clientFd_);
        clientFd_ = -1;
    }
    session_.reset();
    player_.reset();
    ::close(listenFd_);
    listenFd_ = -1;
    for (int& end : wakePipe_) {
        if (end >= 0) ::close(end);
        end = -1;
    }
    ::unlink(options_.socketPath.c_str());
    std::lock_guard<std::mutex> lock(statusMutex_);
    launched_ = false;
    status_ = util::Json();
}

void MediaPlayerService::dropClient() {
    {
        std::lock_guard<std::mutex> lock(clientMutex_);
        if (clientFd_ < 0) return;
        ::close(clientFd_);
        clientFd_ = -1;
    }
    // The receiver went away without saying "stop" (crash or restart).
    worker_.post([this] {
        bool wasLaunched = false;
        {
            std::lock_guard<std::mutex> lock(statusMutex_);
            wasLaunched = launched_;
            launched_ = false;
        }
        if (wasLaunched) session_->onStop();
        refreshStatus();
    });
}

void MediaPlayerService::ioLoop() {
    std::string pending;
    while (running_) {
        int clientFd = -1;
        {
            std::lock_guard<std::mutex> lock(clientMutex_);
            clientFd = clientFd_;
        }
        pollfd fds[3] = {{wakePipe_[0], POLLIN, 0}, {listenFd_, POLLIN, 0}, {clientFd, POLLIN, 0}};
        const int count = ::poll(fds, clientFd >= 0 ? 3 : 2, -1);
        if (count < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (fds[0].revents) break;  // stop() woke us

        if (fds[1].revents & POLLIN) {
            const int accepted = ::accept4(listenFd_, nullptr, nullptr, SOCK_CLOEXEC);
            if (accepted >= 0) {
                ucred peer{};
                socklen_t len = sizeof(peer);
                if (::getsockopt(accepted, SOL_SOCKET, SO_PEERCRED, &peer, &len) != 0 ||
                    peer.uid != ::getuid()) {
                    ::close(accepted);  // only our own user's cast_receiver
                } else {
                    dropClient();  // one receiver at a time; the newest wins
                    pending.clear();
                    std::lock_guard<std::mutex> lock(clientMutex_);
                    clientFd_ = accepted;
                }
                continue;
            }
        }

        if (clientFd >= 0 && fds[2].revents) {
            char buffer[4096];
            const ssize_t n = ::recv(clientFd, buffer, sizeof(buffer), 0);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) {
                dropClient();
                pending.clear();
                continue;
            }
            pending.append(buffer, static_cast<std::size_t>(n));
            std::size_t start = 0;
            for (std::size_t nl; (nl = pending.find('\n', start)) != std::string::npos; start = nl + 1) {
                std::string line = pending.substr(start, nl - start);
                worker_.post([this, line = std::move(line)] { handleRelayLine(line); });
            }
            pending.erase(0, start);
            if (pending.size() > kMaxLine) {
                platform::Logger::instance().warn(kModule, "Dropping relay connection: line too long");
                dropClient();
                pending.clear();
            }
        }
    }
}

void MediaPlayerService::handleRelayLine(const std::string& line) {
    std::optional<util::Json> parsed = util::Json::tryParse(line);
    if (!parsed || !parsed->isObject()) return;
    const util::Json& msg = *parsed;
    const util::Json* type = msg.find("type");
    if (!type || !type->isString()) return;

    if (type->asString() == "launch") {
        session_->onLaunch();
        std::lock_guard<std::mutex> lock(statusMutex_);
        launched_ = true;
        platform::Logger::instance().info(kModule, "Default Media Receiver launched by a sender");
    } else if (type->asString() == "stop") {
        session_->onStop();
        std::lock_guard<std::mutex> lock(statusMutex_);
        launched_ = false;
        platform::Logger::instance().info(kModule, "Default Media Receiver stopped");
    } else if (type->asString() == "message") {
        const util::Json* source = msg.find("source");
        const util::Json* ns = msg.find("ns");
        const util::Json* data = msg.find("data");
        if (source && source->isString() && ns && ns->isString() && data && data->isString() &&
            ns->asString() == CastMediaSession::kNamespace) {
            session_->onMessage(source->asString(), data->asString());
        }
    }
    refreshStatus();
}

void MediaPlayerService::sendToRelay(const std::string& destination, const std::string& data) {
    util::Json out = util::Json::object();
    out["type"] = "message";
    out["destination"] = destination;
    out["ns"] = CastMediaSession::kNamespace;
    out["data"] = data;
    const std::string line = out.dump() + "\n";
    std::lock_guard<std::mutex> lock(clientMutex_);
    if (clientFd_ < 0) return;
    std::size_t written = 0;
    while (written < line.size()) {
        const ssize_t n = ::send(clientFd_, line.data() + written, line.size() - written, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return;  // the io thread notices the broken connection
        }
        written += static_cast<std::size_t>(n);
    }
}

void MediaPlayerService::refreshStatus() {
    util::Json described = session_->describe();
    std::lock_guard<std::mutex> lock(statusMutex_);
    status_ = std::move(described);
}

util::Json MediaPlayerService::status() const {
    util::Json out = util::Json::object();
    out["running"] = running_.load();
    std::lock_guard<std::mutex> lock(statusMutex_);
    out["launched"] = launched_;
    if (status_.isObject()) {
        for (const auto& [key, value] : status_.asObject()) out[key] = value;
    }
    return out;
}

} // namespace titans::media
