#include "media/MpvPlayer.hpp"

#include "platform/logging/Logger.hpp"

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#include <utility>

namespace titans::media {

namespace {

constexpr const char* kModule = "mpv";
constexpr auto kConnectTimeout = std::chrono::seconds(5);

std::string formatSeconds(double seconds) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.3f", seconds);
    return buffer;
}

} // namespace

MpvPlayer::MpvPlayer(MpvOptions options, EventHandler onEvent)
    : options_(std::move(options)), onEvent_(std::move(onEvent)) {}

MpvPlayer::~MpvPlayer() { stop(); }

std::vector<std::string> MpvPlayer::buildArguments(const MpvOptions& options) {
    std::vector<std::string> args = {
        "--no-config",           // predictable behaviour, ignore ~/.config/mpv
        "--idle=yes",            // stay alive between items
        "--force-window=yes",
        "--keep-open=no",        // report end-of-file instead of pausing on it
        "--no-terminal",
        "--msg-level=all=warn",
        "--ytdl=no",             // play media URLs only, like the Cast receiver
        "--title=Titans Cast: ${media-title}",
        "--input-ipc-server=" + options.ipcSocketPath,
        options.hardwareDecode ? "--hwdec=auto-safe" : "--hwdec=no",
    };
    if (options.fullscreen) args.emplace_back("--fullscreen");
    if (options.displayIndex > 0) {
        args.push_back("--screen=" + std::to_string(options.displayIndex));
        args.push_back("--fs-screen=" + std::to_string(options.displayIndex));
    }
    if (!options.audioDevice.empty() && options.audioDevice != "default") {
        args.push_back("--audio-device=" + options.audioDevice);
    }
    return args;
}

void MpvPlayer::emit(std::uint64_t generation, PlayerEvent event, const std::string& detail) {
    if (generation != generation_.load()) return;  // from an mpv we already stopped
    if (onEvent_) onEvent_(event, detail);
}

bool MpvPlayer::ensureRunning(std::string* errorOut) {
    {
        std::lock_guard<std::mutex> lock(writeMutex_);
        if (fd_ >= 0 && process_.isRunning()) return true;
    }
    shutdownConnection();
    process_.stop();

    if (options_.ipcSocketPath.empty() ||
        options_.ipcSocketPath.size() >= sizeof(sockaddr_un::sun_path)) {
        if (errorOut) *errorOut = "invalid mpv IPC socket path";
        return false;
    }
    ::unlink(options_.ipcSocketPath.c_str());

    const std::uint64_t generation = ++generation_;
    platform::ProcessSpec spec;
    spec.executable = options_.executable;
    spec.arguments = buildArguments(options_);
    spec.restartOnFailure = false;
    auto onOutput = [](const std::string& line) {
        platform::Logger::instance().debug(kModule, line);
    };
    auto onExit = [this, generation](const platform::ProcessStatus& status) {
        if (generation != generation_.load()) return;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            state_ = PlayerSnapshot{};
        }
        platform::Logger::instance().info(
            kModule, "mpv exited",
            {{"code", status.lastExitCode ? std::to_string(*status.lastExitCode) : "-"}});
        emit(generation, PlayerEvent::Closed);
    };
    if (!process_.start(std::move(spec), onOutput, onExit, errorOut)) return false;

    // mpv creates its IPC socket shortly after starting.
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, options_.ipcSocketPath.c_str(), options_.ipcSocketPath.size() + 1);
    const auto deadline = std::chrono::steady_clock::now() + kConnectTimeout;
    int fd = -1;
    while (std::chrono::steady_clock::now() < deadline && process_.isRunning()) {
        fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0) break;
        if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) break;
        ::close(fd);
        fd = -1;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (fd < 0) {
        ++generation_;
        process_.stop();
        if (errorOut) *errorOut = "mpv did not open its IPC socket";
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(writeMutex_);
        fd_ = fd;
    }
    reader_ = std::thread(&MpvPlayer::readLoop, this, fd, generation);

    const char* observed[] = {"pause", "paused-for-cache", "time-pos", "duration", "volume", "mute"};
    int id = 1;
    for (const char* property : observed) {
        command(util::Json(util::Json::Array{"observe_property", id++, property}));
    }
    return true;
}

bool MpvPlayer::command(const util::Json& args) {
    util::Json request = util::Json::object();
    request["command"] = args;
    const std::string line = request.dump() + "\n";
    std::lock_guard<std::mutex> lock(writeMutex_);
    if (fd_ < 0) return false;
    std::size_t written = 0;
    while (written < line.size()) {
        const ssize_t n = ::send(fd_, line.data() + written, line.size() - written, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        written += static_cast<std::size_t>(n);
    }
    return true;
}

void MpvPlayer::shutdownConnection() {
    int fd = -1;
    {
        std::lock_guard<std::mutex> lock(writeMutex_);
        fd = fd_;
        fd_ = -1;
        if (fd >= 0) ::shutdown(fd, SHUT_RDWR);
    }
    if (reader_.joinable()) reader_.join();
    if (fd >= 0) ::close(fd);
}

void MpvPlayer::readLoop(int fd, std::uint64_t generation) {
    std::string pending;
    char buffer[4096];
    while (true) {
        const ssize_t n = ::recv(fd, buffer, sizeof(buffer), 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        pending.append(buffer, static_cast<std::size_t>(n));
        std::size_t start = 0;
        for (std::size_t nl; (nl = pending.find('\n', start)) != std::string::npos; start = nl + 1) {
            handleLine(pending.substr(start, nl - start), generation);
        }
        pending.erase(0, start);
    }
}

void MpvPlayer::handleLine(const std::string& line, std::uint64_t generation) {
    std::optional<util::Json> parsed = util::Json::tryParse(line);
    if (!parsed || !parsed->isObject()) return;
    const util::Json& msg = *parsed;
    const util::Json* event = msg.find("event");
    if (!event || !event->isString()) return;  // a command reply
    const std::string& name = event->asString();

    if (name == "property-change") {
        const util::Json* prop = msg.find("name");
        const util::Json* data = msg.find("data");
        if (!prop || !prop->isString()) return;
        bool stateChanged = false;
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            const std::string& p = prop->asString();
            const bool hasNumber = data && data->isNumber();
            const bool hasBool = data && data->isBool();
            if (p == "pause" && hasBool) {
                stateChanged = state_.paused != data->asBool();
                state_.paused = data->asBool();
            } else if (p == "paused-for-cache" && hasBool) {
                stateChanged = state_.buffering != data->asBool();
                state_.buffering = data->asBool();
            } else if (p == "time-pos" && hasNumber) {
                state_.position = data->asDouble();
            } else if (p == "duration") {
                state_.duration = hasNumber ? data->asDouble() : -1.0;
            } else if (p == "volume" && hasNumber) {
                state_.volume = data->asDouble() / 100.0;
            } else if (p == "mute" && hasBool) {
                state_.muted = data->asBool();
            }
        }
        if (stateChanged) emit(generation, PlayerEvent::StateChanged);
    } else if (name == "file-loaded") {
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            state_.loading = false;
            state_.active = true;
        }
        emit(generation, PlayerEvent::Loaded);
    } else if (name == "end-file") {
        const util::Json* reason = msg.find("reason");
        const std::string why = reason && reason->isString() ? reason->asString() : "";
        if (why == "eof" || why == "error") {
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                state_.active = false;
                state_.loading = false;
            }
            if (why == "eof") {
                emit(generation, PlayerEvent::Ended);
            } else {
                const util::Json* fileError = msg.find("file_error");
                emit(generation, PlayerEvent::Failed,
                     fileError && fileError->isString() ? fileError->asString() : "playback error");
            }
        }
        // "stop" (replaced by the next item) and "quit" (exit handler) need nothing.
    }
}

bool MpvPlayer::load(const std::string& url, double startTime, bool autoplay,
                     const std::string& title, std::string* errorOut) {
    if (!ensureRunning(errorOut)) return false;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        const double volume = state_.volume;
        const bool muted = state_.muted;
        state_ = PlayerSnapshot{};
        state_.active = true;
        state_.loading = true;
        state_.paused = !autoplay;
        state_.position = startTime;
        state_.volume = volume;
        state_.muted = muted;
    }
    using Arr = util::Json::Array;
    bool ok = command(util::Json(Arr{"set_property", "pause", !autoplay}));
    ok = ok && command(util::Json(Arr{"set_property", "start",
                                      startTime > 0 ? "+" + formatSeconds(startTime) : "none"}));
    ok = ok && command(util::Json(Arr{"set_property", "force-media-title", title}));
    ok = ok && command(util::Json(Arr{"loadfile", url, "replace"}));
    if (!ok && errorOut) *errorOut = "lost connection to mpv";
    return ok;
}

void MpvPlayer::play() {
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        state_.paused = false;
    }
    command(util::Json(util::Json::Array{"set_property", "pause", false}));
}

void MpvPlayer::pause() {
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        state_.paused = true;
    }
    command(util::Json(util::Json::Array{"set_property", "pause", true}));
}

void MpvPlayer::seek(double seconds) {
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        state_.position = seconds;
    }
    command(util::Json(util::Json::Array{"seek", formatSeconds(seconds), "absolute"}));
}

void MpvPlayer::setVolume(double level) {
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        state_.volume = level;
    }
    command(util::Json(util::Json::Array{"set_property", "volume", level * 100.0}));
}

void MpvPlayer::setMuted(bool muted) {
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        state_.muted = muted;
    }
    command(util::Json(util::Json::Array{"set_property", "mute", muted}));
}

void MpvPlayer::stop() {
    ++generation_;  // silence events from the instance being stopped
    command(util::Json(util::Json::Array{"quit"}));
    shutdownConnection();
    process_.stop(std::chrono::seconds(2));
    if (!options_.ipcSocketPath.empty()) ::unlink(options_.ipcSocketPath.c_str());
    std::lock_guard<std::mutex> lock(stateMutex_);
    const double volume = state_.volume;
    const bool muted = state_.muted;
    state_ = PlayerSnapshot{};
    state_.volume = volume;
    state_.muted = muted;
}

PlayerSnapshot MpvPlayer::snapshot() const {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return state_;
}

} // namespace titans::media
