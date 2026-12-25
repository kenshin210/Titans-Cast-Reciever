#include "core/ConfigManager.hpp"
#include "media/CastMediaSession.hpp"
#include "media/MediaPlayerService.hpp"
#include "media/MpvPlayer.hpp"

#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using titans::media::CastMediaSession;
using titans::media::MediaPlayerOptions;
using titans::media::MediaPlayerService;
using titans::media::MpvOptions;
using titans::media::MpvPlayer;
using titans::media::PlayerBackend;
using titans::media::PlayerEvent;
using titans::media::PlayerSnapshot;
using titans::util::Json;
using namespace std::chrono_literals;

namespace fs = std::filesystem;

namespace {

class FakePlayer final : public PlayerBackend {
public:
    bool load(const std::string& url, double startTime, bool autoplay, const std::string& title,
              std::string* errorOut) override {
        std::lock_guard<std::mutex> lock(mutex);
        if (failLoad) {
            if (errorOut) *errorOut = "fake failure";
            return false;
        }
        loads.push_back(url);
        lastTitle = title;
        state = PlayerSnapshot{};
        state.active = true;
        state.loading = true;
        state.paused = !autoplay;
        state.position = startTime;
        return true;
    }
    void play() override { std::lock_guard<std::mutex> l(mutex); state.paused = false; }
    void pause() override { std::lock_guard<std::mutex> l(mutex); state.paused = true; }
    void seek(double s) override { std::lock_guard<std::mutex> l(mutex); state.position = s; }
    void stop() override { std::lock_guard<std::mutex> l(mutex); ++stops; state = PlayerSnapshot{}; }
    void setVolume(double v) override { std::lock_guard<std::mutex> l(mutex); state.volume = v; }
    void setMuted(bool m) override { std::lock_guard<std::mutex> l(mutex); state.muted = m; }
    PlayerSnapshot snapshot() const override { std::lock_guard<std::mutex> l(mutex); return state; }

    void finishLoading(double duration) {
        std::lock_guard<std::mutex> l(mutex);
        state.loading = false;
        state.duration = duration;
    }

    mutable std::mutex mutex;
    PlayerSnapshot state;
    std::vector<std::string> loads;
    std::string lastTitle;
    int stops = 0;
    bool failLoad = false;
};

struct Sent {
    std::string destination;
    Json message;
};

struct Harness {
    FakePlayer player;
    std::vector<Sent> sent;
    CastMediaSession session{player, [this](const std::string& d, const std::string& data) {
                                 sent.push_back({d, Json::parse(data)});
                             }};

    void send(const std::string& json) { session.onMessage("sender-1", json); }
    const Sent& last() const {
        assert(!sent.empty());
        return sent.back();
    }
};

const std::string kLoad =
    R"({"type":"LOAD","requestId":7,"autoplay":true,"currentTime":12,)"
    R"("media":{"contentId":"https://example.com/video.mp4","contentType":"video/mp4",)"
    R"("streamType":"BUFFERED","metadata":{"title":"Big Buck Bunny"}}})";

void testLoadThenStatus() {
    Harness h;
    h.session.onLaunch();
    h.send(kLoad);
    assert(h.player.loads.size() == 1);
    assert(h.player.loads[0] == "https://example.com/video.mp4");
    assert(h.player.lastTitle == "Big Buck Bunny");
    assert(h.player.state.position == 12);
    assert(h.sent.empty());  // the reply waits for the player
    assert(h.session.playerState() == "BUFFERING");

    h.player.finishLoading(600);
    h.session.onPlayerEvent(PlayerEvent::Loaded, "");
    assert(h.sent.size() == 2);
    const Sent& reply = h.sent[0];
    assert(reply.destination == "sender-1");
    assert(reply.message.at("type").asString() == "MEDIA_STATUS");
    assert(reply.message.at("requestId").asInt() == 7);
    const Json& status = reply.message.at("status").asArray().at(0);
    assert(status.at("mediaSessionId").asInt() == 1);
    assert(status.at("playerState").asString() == "PLAYING");
    assert(status.at("supportedMediaCommands").asInt() == 15);
    assert(status.at("media").at("contentId").asString() == "https://example.com/video.mp4");
    assert(status.at("media").at("duration").asDouble() == 600);
    assert(h.sent[1].destination == CastMediaSession::kBroadcast);
    assert(h.sent[1].message.at("requestId").asInt() == 0);
}

void testControls() {
    Harness h;
    h.send(kLoad);
    h.player.finishLoading(600);
    h.session.onPlayerEvent(PlayerEvent::Loaded, "");
    h.sent.clear();

    h.send(R"({"type":"PAUSE","requestId":8,"mediaSessionId":1})");
    assert(h.player.state.paused);
    assert(h.last().message.at("requestId").asInt() == 8);
    assert(h.last().message.at("status").asArray().at(0).at("playerState").asString() == "PAUSED");

    h.send(R"({"type":"SEEK","requestId":9,"mediaSessionId":1,"currentTime":100,"resumeState":"PLAYBACK_START"})");
    assert(h.player.state.position == 100);
    assert(!h.player.state.paused);

    h.send(R"({"type":"SEEK","requestId":10,"mediaSessionId":1,"relativeTime":-30})");
    assert(h.player.state.position == 70);

    h.send(R"({"type":"SET_VOLUME","requestId":11,"mediaSessionId":1,"volume":{"level":0.25,"muted":true}})");
    assert(h.player.state.volume == 0.25);
    assert(h.player.state.muted);
    const Json& vol = h.last().message.at("status").asArray().at(0).at("volume");
    assert(vol.at("level").asDouble() == 0.25 && vol.at("muted").asBool());

    h.send(R"({"type":"PLAY","requestId":12,"mediaSessionId":99})");
    assert(h.last().message.at("type").asString() == "INVALID_REQUEST");
    assert(h.last().message.at("reason").asString() == "INVALID_MEDIA_SESSION_ID");

    h.send(R"({"type":"QUEUE_INSERT","requestId":13})");
    assert(h.last().message.at("reason").asString() == "INVALID_COMMAND");

    h.send(R"({"type":"STOP","requestId":14,"mediaSessionId":1})");
    assert(h.player.stops == 1);
    const Json& stopped = h.last().message.at("status").asArray().at(0);
    assert(stopped.at("playerState").asString() == "IDLE");
    assert(stopped.at("idleReason").asString() == "CANCELLED");
    assert(!h.session.hasMedia());

    h.send(R"({"type":"GET_STATUS","requestId":15})");
    assert(h.last().message.at("status").asArray().empty());
}

void testEndAndErrors() {
    Harness h;
    h.send(kLoad);
    h.session.onPlayerEvent(PlayerEvent::Loaded, "");
    h.sent.clear();
    h.session.onPlayerEvent(PlayerEvent::Ended, "");
    assert(h.last().destination == CastMediaSession::kBroadcast);
    assert(h.last().message.at("status").asArray().at(0).at("idleReason").asString() == "FINISHED");
    assert(!h.session.hasMedia());

    // A failure while loading answers the LOAD with LOAD_FAILED.
    h.send(kLoad);
    h.session.onPlayerEvent(PlayerEvent::Failed, "unrecognized file format");
    assert(h.last().message.at("type").asString() == "LOAD_FAILED");
    assert(h.last().message.at("requestId").asInt() == 7);
    assert(h.session.describe().at("lastError").asString() == "unrecognized file format");

    // Failure mid-playback ends the session with idleReason ERROR.
    h.send(kLoad);
    h.session.onPlayerEvent(PlayerEvent::Loaded, "");
    h.session.onPlayerEvent(PlayerEvent::Failed, "network error");
    assert(h.last().message.at("status").asArray().at(0).at("idleReason").asString() == "ERROR");

    // The user closing the mpv window cancels.
    h.send(kLoad);
    h.session.onPlayerEvent(PlayerEvent::Loaded, "");
    h.session.onPlayerEvent(PlayerEvent::Closed, "");
    assert(h.last().message.at("status").asArray().at(0).at("idleReason").asString() == "CANCELLED");

    // A second LOAD interrupts the first.
    h.send(kLoad);
    h.session.onPlayerEvent(PlayerEvent::Loaded, "");
    h.sent.clear();
    h.send(kLoad);
    assert(h.sent.at(0).message.at("status").asArray().at(0).at("idleReason").asString() == "INTERRUPTED");
    assert(h.session.mediaSessionId() > 1);

    // Pause/buffering changes are broadcast once per change.
    h.player.finishLoading(-1);
    h.session.onPlayerEvent(PlayerEvent::Loaded, "");
    h.sent.clear();
    h.player.pause();
    h.session.onPlayerEvent(PlayerEvent::StateChanged, "");
    h.session.onPlayerEvent(PlayerEvent::StateChanged, "");
    assert(h.sent.size() == 1);
    assert(h.sent[0].message.at("status").asArray().at(0).at("playerState").asString() == "PAUSED");
}

void testRejectsUnsafeUrls() {
    assert(CastMediaSession::isAllowedUrl("https://example.com/a.m3u8"));
    assert(CastMediaSession::isAllowedUrl("http://10.0.0.2:8000/a.mp4"));
    assert(!CastMediaSession::isAllowedUrl("file:///etc/passwd"));
    assert(!CastMediaSession::isAllowedUrl("/home/user/video.mp4"));
    assert(!CastMediaSession::isAllowedUrl("av://v4l2:/dev/video0"));
    assert(!CastMediaSession::isAllowedUrl("https://example.com/a\nb"));
    assert(!CastMediaSession::isAllowedUrl(""));

    Harness h;
    h.send(R"({"type":"LOAD","requestId":3,"media":{"contentId":"file:///etc/passwd"}})");
    assert(h.player.loads.empty());
    assert(h.last().message.at("type").asString() == "LOAD_FAILED");
    h.send(R"({"type":"LOAD","requestId":4})");
    assert(h.last().message.at("type").asString() == "LOAD_FAILED");
    h.player.failLoad = true;
    h.send(kLoad);
    assert(h.last().message.at("type").asString() == "LOAD_FAILED");
    assert(!h.session.hasMedia());
    h.session.onMessage("x", "not json");  // ignored, no crash
    // contentUrl takes precedence over contentId.
    h.player.failLoad = false;
    h.send(R"({"type":"LOAD","requestId":5,"media":{"contentId":"abc123","contentUrl":"https://cdn.example/x.mp4"}})");
    assert(h.player.loads.back() == "https://cdn.example/x.mp4");
}

void testMpvArguments() {
    MpvOptions options;
    options.ipcSocketPath = "/tmp/x.sock";
    options.fullscreen = true;
    options.audioDevice = "pipewire/alsa_output.hdmi";
    options.displayIndex = 1;
    const std::vector<std::string> args = MpvPlayer::buildArguments(options);
    auto has = [&](const std::string& a) { return std::find(args.begin(), args.end(), a) != args.end(); };
    assert(has("--input-ipc-server=/tmp/x.sock"));
    assert(has("--fullscreen"));
    assert(has("--ytdl=no"));
    assert(has("--hwdec=auto-safe"));
    assert(has("--audio-device=pipewire/alsa_output.hdmi"));
    assert(has("--fs-screen=1"));
    options.fullscreen = false;
    options.hardwareDecode = false;
    options.audioDevice = "default";
    options.displayIndex = 0;
    const std::vector<std::string> plain = MpvPlayer::buildArguments(options);
    assert(std::find(plain.begin(), plain.end(), "--fullscreen") == plain.end());
    assert(std::find(plain.begin(), plain.end(), "--hwdec=no") != plain.end());
    for (const std::string& a : plain) assert(a.rfind("--audio-device", 0) != 0);
}

// A relay client (what the patched cast_receiver does) talking to the service.
class RelayClient {
public:
    explicit RelayClient(const std::string& path) {
        fd_ = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
        const int rc = ::connect(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
        assert(rc == 0);
        (void)rc;
    }
    ~RelayClient() { close(); }
    void close() {
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
    }
    void sendLine(const Json& value) {
        const std::string line = value.dump() + "\n";
        const ssize_t n = ::send(fd_, line.data(), line.size(), MSG_NOSIGNAL);
        assert(n == static_cast<ssize_t>(line.size()));
        (void)n;
    }
    void sendMessage(const std::string& data) {
        Json msg = Json::object();
        msg["type"] = "message";
        msg["source"] = "sender-42";
        msg["ns"] = CastMediaSession::kNamespace;
        msg["data"] = data;
        sendLine(msg);
    }
    // Next line within the timeout, or nullopt.
    std::optional<Json> readLine(std::chrono::milliseconds timeout = 3s) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (true) {
            if (const auto nl = buffer_.find('\n'); nl != std::string::npos) {
                std::string line = buffer_.substr(0, nl);
                buffer_.erase(0, nl + 1);
                return Json::parse(line);
            }
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now());
            if (left.count() <= 0) return std::nullopt;
            pollfd p{fd_, POLLIN, 0};
            if (::poll(&p, 1, static_cast<int>(left.count())) <= 0) return std::nullopt;
            char buf[4096];
            const ssize_t n = ::recv(fd_, buf, sizeof(buf), 0);
            if (n <= 0) return std::nullopt;
            buffer_.append(buf, static_cast<std::size_t>(n));
        }
    }

private:
    int fd_ = -1;
    std::string buffer_;
};

template <typename Pred>
bool waitFor(Pred pred, std::chrono::milliseconds timeout = 3s) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(10ms);
    }
    return pred();
}

void testServiceRelay() {
    const fs::path dir = fs::temp_directory_path() / ("titans-media-test-" + std::to_string(::getpid()));
    fs::create_directories(dir);
    FakePlayer* fake = nullptr;
    MpvPlayer::EventHandler emitEvent;
    MediaPlayerService service([&](const MediaPlayerOptions&, MpvPlayer::EventHandler onEvent) {
        auto player = std::make_unique<FakePlayer>();
        fake = player.get();
        emitEvent = std::move(onEvent);
        return std::unique_ptr<PlayerBackend>(std::move(player));
    });
    MediaPlayerOptions options;
    options.socketPath = (dir / "media.sock").string();
    std::string error;
    const bool started = service.start(options, &error);
    assert(started);
    (void)started;
    assert(fs::exists(options.socketPath));
    assert((fs::status(options.socketPath).permissions() & fs::perms::others_all) == fs::perms::none);

    // A second instance must not steal a live socket.
    MediaPlayerService other([](const MediaPlayerOptions&, MpvPlayer::EventHandler) {
        return std::unique_ptr<PlayerBackend>(new FakePlayer());
    });
    assert(!other.start(options, &error));
    assert(error.find("in use") != std::string::npos);

    {
        RelayClient relay(options.socketPath);
        Json launch = Json::object();
        launch["type"] = "launch";
        relay.sendLine(launch);
        assert(waitFor([&] { return service.status().at("launched").asBool(); }));

        relay.sendMessage(kLoad);
        assert(waitFor([&] { return fake->snapshot().active; }));
        fake->finishLoading(42);
        emitEvent(PlayerEvent::Loaded, "");

        std::optional<Json> reply = relay.readLine();
        assert(reply);
        assert(reply->at("type").asString() == "message");
        assert(reply->at("destination").asString() == "sender-42");
        assert(reply->at("ns").asString() == CastMediaSession::kNamespace);
        const Json status = Json::parse(reply->at("data").asString());
        assert(status.at("type").asString() == "MEDIA_STATUS");
        assert(status.at("requestId").asInt() == 7);
        std::optional<Json> broadcast = relay.readLine();
        assert(broadcast && broadcast->at("destination").asString() == "*");
        assert(waitFor([&] { return service.status().at("playerState").asString() == "PLAYING"; }));
        assert(service.status().at("title").asString() == "Big Buck Bunny");

        // Messages in other namespaces are not ours.
        Json foreign = Json::object();
        foreign["type"] = "message";
        foreign["source"] = "sender-42";
        foreign["ns"] = "urn:x-cast:com.example";
        foreign["data"] = R"({"type":"GET_STATUS","requestId":1})";
        relay.sendLine(foreign);
        assert(!relay.readLine(200ms));

        // The receiver vanishing (crash) stops playback.
        relay.close();
        assert(waitFor([&] { return fake->stops > 0; }));
        assert(waitFor([&] { return !service.status().at("launched").asBool(); }));
    }

    // A reconnecting receiver works again; an explicit stop stops the player.
    {
        RelayClient relay(options.socketPath);
        Json launch = Json::object();
        launch["type"] = "launch";
        relay.sendLine(launch);
        relay.sendMessage(R"({"type":"GET_STATUS","requestId":5})");
        std::optional<Json> reply = relay.readLine();
        assert(reply);
        assert(Json::parse(reply->at("data").asString()).at("status").asArray().empty());
        const int stopsBefore = fake->stops;
        Json stop = Json::object();
        stop["type"] = "stop";
        relay.sendLine(stop);
        assert(waitFor([&] { return fake->stops > stopsBefore; }));
    }

    service.stop();
    assert(!fs::exists(options.socketPath));
    fs::remove_all(dir);
}

void testConfigFields() {
    titans::core::ConfigManager manager;
    titans::core::ReceiverConfig cfg = manager.get();
    assert(cfg.mediaPlayer);
    assert(cfg.mpvPath == "mpv");
    assert(titans::core::ConfigManager::validate(cfg).valid);
    cfg.mpvPath = "";
    assert(!titans::core::ConfigManager::validate(cfg).valid);
}

} // namespace

int main() {
    testLoadThenStatus();
    testControls();
    testEndAndErrors();
    testRejectsUnsafeUrls();
    testMpvArguments();
    testServiceRelay();
    testConfigFields();
    std::cout << "[PASS] test_media_player\n";
    return 0;
}
