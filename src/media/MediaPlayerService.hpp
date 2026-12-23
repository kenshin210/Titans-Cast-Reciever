#pragma once

#include "media/CastMediaSession.hpp"
#include "media/MpvPlayer.hpp"
#include "platform/threading/TaskRunner.hpp"
#include "utilities/Json.hpp"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace titans::media {

struct MediaPlayerOptions {
    std::string socketPath;  // relay socket Open Screen connects to
    MpvOptions mpv;
};

// Titans' Default Media Receiver. Open Screen's cast_receiver (with Titans'
// relay patch) connects to `socketPath` when a sender launches app CC1AD845 and
// forwards the media namespace as newline-delimited JSON:
//   in:  {"type":"launch"} | {"type":"stop"} |
//        {"type":"message","source":ID,"ns":NS,"data":"<json>"}
//   out: {"type":"message","destination":ID|"*","ns":NS,"data":"<json>"}
// Messages are handled by CastMediaSession on a single worker thread, which
// plays the media with mpv.
class MediaPlayerService {
public:
    using BackendFactory =
        std::function<std::unique_ptr<PlayerBackend>(const MediaPlayerOptions&, MpvPlayer::EventHandler)>;

    // Default factory: an MpvPlayer.
    MediaPlayerService();
    explicit MediaPlayerService(BackendFactory factory);
    ~MediaPlayerService();
    MediaPlayerService(const MediaPlayerService&) = delete;
    MediaPlayerService& operator=(const MediaPlayerService&) = delete;

    bool start(const MediaPlayerOptions& options, std::string* errorOut = nullptr);
    void stop() noexcept;

    [[nodiscard]] bool isRunning() const noexcept { return running_.load(); }
    [[nodiscard]] std::string socketPath() const;
    [[nodiscard]] util::Json status() const;

private:
    void ioLoop();
    void handleRelayLine(const std::string& line);
    void sendToRelay(const std::string& destination, const std::string& data);
    void dropClient();  // io thread only
    void refreshStatus();  // worker thread only

    BackendFactory factory_;
    MediaPlayerOptions options_;
    platform::TaskRunner worker_{"titans-media"};
    std::unique_ptr<PlayerBackend> player_;
    std::unique_ptr<CastMediaSession> session_;

    std::atomic_bool running_{false};
    int listenFd_ = -1;
    int wakePipe_[2] = {-1, -1};
    std::thread io_;

    mutable std::mutex clientMutex_;
    int clientFd_ = -1;

    mutable std::mutex statusMutex_;
    bool launched_ = false;
    util::Json status_;
};

} // namespace titans::media
