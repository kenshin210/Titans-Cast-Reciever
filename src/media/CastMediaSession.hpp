#pragma once

#include "utilities/Json.hpp"

#include <cstdint>
#include <functional>
#include <string>

namespace titans::media {

// What the player reports about the current item.
struct PlayerSnapshot {
    bool active = false;     // an item is loaded or loading
    bool loading = false;    // load requested, first frame not ready yet
    bool paused = false;
    bool buffering = false;  // stalled waiting for network data
    double position = 0.0;   // seconds
    double duration = -1.0;  // seconds; < 0 when unknown (live streams)
    double volume = 1.0;     // 0..1
    bool muted = false;
};

enum class PlayerEvent {
    Loaded,        // the item started (or is ready, if paused)
    Ended,         // reached the end
    Failed,        // could not be played; detail says why
    Closed,        // the player went away (user closed the window, crash)
    StateChanged,  // paused / buffering changed
};
const char* toString(PlayerEvent event) noexcept;

// A local media player the session drives (mpv in production, a fake in tests).
class PlayerBackend {
public:
    virtual ~PlayerBackend() = default;
    // Starts loading `url`; completion is reported with Loaded or Failed.
    virtual bool load(const std::string& url, double startTime, bool autoplay,
                      const std::string& title, std::string* errorOut) = 0;
    virtual void play() = 0;
    virtual void pause() = 0;
    virtual void seek(double seconds) = 0;
    virtual void stop() = 0;  // stop playback and close the player window
    virtual void setVolume(double level) = 0;
    virtual void setMuted(bool muted) = 0;
    [[nodiscard]] virtual PlayerSnapshot snapshot() const = 0;
};

// Implements the receiver side of the Cast media namespace
// (urn:x-cast:com.google.cast.media) for the Default Media Receiver: LOAD,
// GET_STATUS, PLAY, PAUSE, SEEK, STOP and SET_VOLUME, answering with
// MEDIA_STATUS / LOAD_FAILED / INVALID_REQUEST. Not thread-safe: call every
// method from one thread.
class CastMediaSession {
public:
    static constexpr const char* kNamespace = "urn:x-cast:com.google.cast.media";
    static constexpr const char* kBroadcast = "*";
    // PAUSE | SEEK | STREAM_VOLUME | STREAM_MUTE
    static constexpr int kSupportedMediaCommands = 1 | 2 | 4 | 8;

    // Sends `data` (a JSON message) to a sender id, or to kBroadcast.
    using Sender = std::function<void(const std::string& destination, const std::string& data)>;

    CastMediaSession(PlayerBackend& player, Sender send);

    void onLaunch();
    void onStop();  // the app was stopped (by a sender or the receiver)
    void onMessage(const std::string& source, const std::string& data);
    void onPlayerEvent(PlayerEvent event, const std::string& detail);

    [[nodiscard]] bool hasMedia() const noexcept { return mediaSessionId_ != 0; }
    [[nodiscard]] std::int64_t mediaSessionId() const noexcept { return mediaSessionId_; }
    [[nodiscard]] std::string playerState() const;
    [[nodiscard]] util::Json describe() const;  // for Titans' status output

    // Accepts http(s) URLs only: a sender must not make mpv open local files.
    [[nodiscard]] static bool isAllowedUrl(const std::string& url);

private:
    void handleLoad(const std::string& source, std::int64_t requestId, const util::Json& msg);
    bool checkSession(const std::string& source, std::int64_t requestId, const util::Json& msg);
    void sendStatus(const std::string& destination, std::int64_t requestId,
                    const std::string& idleReason = {});
    void sendError(const std::string& destination, const std::string& type,
                   std::int64_t requestId, const std::string& reason = {});
    void endSession(const std::string& idleReason);
    [[nodiscard]] util::Json statusEntry(const std::string& idleReason) const;

    PlayerBackend& player_;
    Sender send_;
    std::int64_t nextMediaSessionId_ = 1;
    std::int64_t mediaSessionId_ = 0;  // 0: no media session
    util::Json media_;                 // the MediaInformation from LOAD
    std::int64_t pendingLoadRequest_ = -1;
    std::string pendingLoadSource_;
    std::string lastBroadcastState_;
    std::string lastError_;
};

} // namespace titans::media
