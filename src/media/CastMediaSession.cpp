#include "media/CastMediaSession.hpp"

#include "platform/logging/Logger.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace titans::media {

namespace {

constexpr const char* kModule = "media";
constexpr std::size_t kMaxUrlLength = 8192;

std::int64_t requestIdOf(const util::Json& msg) {
    const util::Json* id = msg.find("requestId");
    return id && id->isNumber() ? (id->isInt() ? id->asInt()
                                               : static_cast<std::int64_t>(id->asDouble()))
                                : 0;
}

double numberOr(const util::Json& msg, const char* key, double fallback) {
    const util::Json* v = msg.find(key);
    return v && v->isNumber() ? v->asDouble() : fallback;
}

std::string stringOr(const util::Json& msg, const char* key) {
    const util::Json* v = msg.find(key);
    return v && v->isString() ? v->asString() : std::string();
}

} // namespace

const char* toString(PlayerEvent event) noexcept {
    switch (event) {
    case PlayerEvent::Loaded: return "loaded";
    case PlayerEvent::Ended: return "ended";
    case PlayerEvent::Failed: return "failed";
    case PlayerEvent::Closed: return "closed";
    case PlayerEvent::StateChanged: return "state-changed";
    }
    return "unknown";
}

CastMediaSession::CastMediaSession(PlayerBackend& player, Sender send)
    : player_(player), send_(std::move(send)) {}

bool CastMediaSession::isAllowedUrl(const std::string& url) {
    if (url.empty() || url.size() > kMaxUrlLength) return false;
    if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) return false;
    // No control characters (mpv's IPC is JSON, but keep the URL sane anyway).
    return std::none_of(url.begin(), url.end(),
                        [](unsigned char c) { return c < 0x20 || c == 0x7f; });
}

void CastMediaSession::onLaunch() {
    mediaSessionId_ = 0;
    media_ = util::Json();
    pendingLoadRequest_ = -1;
    lastBroadcastState_.clear();
    lastError_.clear();
}

void CastMediaSession::onStop() {
    player_.stop();
    mediaSessionId_ = 0;
    media_ = util::Json();
    pendingLoadRequest_ = -1;
    lastBroadcastState_.clear();
}

std::string CastMediaSession::playerState() const {
    if (!hasMedia()) return "IDLE";
    const PlayerSnapshot s = player_.snapshot();
    if (!s.active) return "IDLE";
    if (s.loading || s.buffering) return "BUFFERING";
    return s.paused ? "PAUSED" : "PLAYING";
}

util::Json CastMediaSession::statusEntry(const std::string& idleReason) const {
    const PlayerSnapshot s = player_.snapshot();
    util::Json entry = util::Json::object();
    entry["mediaSessionId"] = mediaSessionId_;
    entry["playbackRate"] = 1;
    entry["playerState"] = idleReason.empty() ? playerState() : std::string("IDLE");
    if (!idleReason.empty()) entry["idleReason"] = idleReason;
    entry["currentTime"] = std::max(0.0, s.position);
    entry["supportedMediaCommands"] = kSupportedMediaCommands;
    util::Json volume = util::Json::object();
    volume["level"] = std::clamp(s.volume, 0.0, 1.0);
    volume["muted"] = s.muted;
    entry["volume"] = volume;
    util::Json media = media_.isObject() ? media_ : util::Json::object();
    if (s.duration >= 0 && std::isfinite(s.duration)) media["duration"] = s.duration;
    entry["media"] = media;
    return entry;
}

void CastMediaSession::sendStatus(const std::string& destination, std::int64_t requestId,
                                  const std::string& idleReason) {
    util::Json msg = util::Json::object();
    msg["type"] = "MEDIA_STATUS";
    msg["requestId"] = requestId;
    util::Json list = util::Json::array();
    if (hasMedia()) list.pushBack(statusEntry(idleReason));
    msg["status"] = list;
    if (destination == kBroadcast) {
        lastBroadcastState_ = idleReason.empty() ? playerState() : std::string("IDLE");
    }
    send_(destination, msg.dump());
}

void CastMediaSession::sendError(const std::string& destination, const std::string& type,
                                 std::int64_t requestId, const std::string& reason) {
    util::Json msg = util::Json::object();
    msg["type"] = type;
    msg["requestId"] = requestId;
    if (!reason.empty()) msg["reason"] = reason;
    send_(destination, msg.dump());
}

void CastMediaSession::endSession(const std::string& idleReason) {
    if (!hasMedia()) return;
    // Senders learn why playback ended from one IDLE status; after that there
    // is no media session (an empty status list).
    sendStatus(kBroadcast, 0, idleReason);
    mediaSessionId_ = 0;
    media_ = util::Json();
}

bool CastMediaSession::checkSession(const std::string& source, std::int64_t requestId,
                                    const util::Json& msg) {
    const util::Json* id = msg.find("mediaSessionId");
    if (!hasMedia() || (id && id->isNumber() && id->asInt() != mediaSessionId_)) {
        sendError(source, "INVALID_REQUEST", requestId, "INVALID_MEDIA_SESSION_ID");
        return false;
    }
    return true;
}

void CastMediaSession::onMessage(const std::string& source, const std::string& data) {
    std::string parseError;
    std::optional<util::Json> parsed = util::Json::tryParse(data, &parseError);
    if (!parsed || !parsed->isObject()) {
        platform::Logger::instance().warn(kModule, "Ignoring malformed media message",
                                          {{"source", source}});
        return;
    }
    const util::Json& msg = *parsed;
    const std::string type = stringOr(msg, "type");
    const std::int64_t requestId = requestIdOf(msg);

    if (type == "LOAD") {
        handleLoad(source, requestId, msg);
    } else if (type == "GET_STATUS") {
        sendStatus(source, requestId);
    } else if (type == "PLAY") {
        if (!checkSession(source, requestId, msg)) return;
        player_.play();
        sendStatus(source, requestId);
    } else if (type == "PAUSE") {
        if (!checkSession(source, requestId, msg)) return;
        player_.pause();
        sendStatus(source, requestId);
    } else if (type == "SEEK") {
        if (!checkSession(source, requestId, msg)) return;
        double target = numberOr(msg, "currentTime", -1.0);
        if (const util::Json* rel = msg.find("relativeTime"); rel && rel->isNumber()) {
            target = player_.snapshot().position + rel->asDouble();
        }
        if (target >= 0) player_.seek(target);
        const std::string resume = stringOr(msg, "resumeState");
        if (resume == "PLAYBACK_START") player_.play();
        else if (resume == "PLAYBACK_PAUSE") player_.pause();
        sendStatus(source, requestId);
    } else if (type == "SET_VOLUME") {
        if (!checkSession(source, requestId, msg)) return;
        if (const util::Json* vol = msg.find("volume"); vol && vol->isObject()) {
            if (const util::Json* level = vol->find("level"); level && level->isNumber()) {
                player_.setVolume(std::clamp(level->asDouble(), 0.0, 1.0));
            }
            if (const util::Json* muted = vol->find("muted"); muted && muted->isBool()) {
                player_.setMuted(muted->asBool());
            }
        }
        sendStatus(source, requestId);
    } else if (type == "STOP") {
        if (!checkSession(source, requestId, msg)) return;
        player_.stop();
        sendStatus(source, requestId, "CANCELLED");
        mediaSessionId_ = 0;
        media_ = util::Json();
    } else {
        sendError(source, "INVALID_REQUEST", requestId, "INVALID_COMMAND");
    }
}

void CastMediaSession::handleLoad(const std::string& source, std::int64_t requestId,
                                  const util::Json& msg) {
    const util::Json* media = msg.find("media");
    if (!media || !media->isObject()) {
        sendError(source, "LOAD_FAILED", requestId);
        return;
    }
    std::string url = stringOr(*media, "contentUrl");
    if (url.empty()) url = stringOr(*media, "contentId");
    if (!isAllowedUrl(url)) {
        platform::Logger::instance().warn(kModule, "Refusing to load a non-http(s) URL");
        sendError(source, "LOAD_FAILED", requestId);
        return;
    }
    if (pendingLoadRequest_ >= 0) {
        sendError(pendingLoadSource_, "LOAD_CANCELLED", pendingLoadRequest_);
        pendingLoadRequest_ = -1;
    }
    if (hasMedia()) endSession("INTERRUPTED");

    const util::Json* autoplayValue = msg.find("autoplay");
    const bool autoplay = !(autoplayValue && autoplayValue->isBool() && !autoplayValue->asBool());
    const double startTime = std::max(0.0, numberOr(msg, "currentTime", 0.0));
    std::string title;
    if (const util::Json* meta = media->find("metadata"); meta && meta->isObject()) {
        title = stringOr(*meta, "title");
    }

    std::string error;
    if (!player_.load(url, startTime, autoplay, title, &error)) {
        lastError_ = error;
        platform::Logger::instance().error(kModule, "Media player failed to start",
                                           {{"error", error}});
        sendError(source, "LOAD_FAILED", requestId);
        return;
    }
    mediaSessionId_ = nextMediaSessionId_++;
    media_ = *media;
    lastError_.clear();
    pendingLoadRequest_ = requestId;
    pendingLoadSource_ = source;
    platform::Logger::instance().info(kModule, "Loading media",
                                      {{"title", title.empty() ? url : title}});
}

void CastMediaSession::onPlayerEvent(PlayerEvent event, const std::string& detail) {
    switch (event) {
    case PlayerEvent::Loaded:
        if (!hasMedia()) return;
        if (pendingLoadRequest_ >= 0) {
            sendStatus(pendingLoadSource_, pendingLoadRequest_);
            pendingLoadRequest_ = -1;
        }
        sendStatus(kBroadcast, 0);
        return;
    case PlayerEvent::Failed:
        lastError_ = detail;
        platform::Logger::instance().warn(kModule, "Media playback failed", {{"error", detail}});
        if (pendingLoadRequest_ >= 0) {
            sendError(pendingLoadSource_, "LOAD_FAILED", pendingLoadRequest_);
            pendingLoadRequest_ = -1;
            mediaSessionId_ = 0;
            media_ = util::Json();
            return;
        }
        endSession("ERROR");
        return;
    case PlayerEvent::Ended:
        endSession("FINISHED");
        return;
    case PlayerEvent::Closed:
        if (pendingLoadRequest_ >= 0) {
            sendError(pendingLoadSource_, "LOAD_CANCELLED", pendingLoadRequest_);
            pendingLoadRequest_ = -1;
        }
        endSession("CANCELLED");
        return;
    case PlayerEvent::StateChanged:
        if (hasMedia() && pendingLoadRequest_ < 0 && playerState() != lastBroadcastState_) {
            sendStatus(kBroadcast, 0);
        }
        return;
    }
}

util::Json CastMediaSession::describe() const {
    util::Json out = util::Json::object();
    out["playerState"] = playerState();
    if (hasMedia()) {
        const PlayerSnapshot s = player_.snapshot();
        out["mediaSessionId"] = mediaSessionId_;
        out["position"] = s.position;
        if (s.duration >= 0) out["duration"] = s.duration;
        if (const util::Json* meta = media_.find("metadata"); meta && meta->isObject()) {
            const std::string title = stringOr(*meta, "title");
            if (!title.empty()) out["title"] = title;
        }
    }
    if (!lastError_.empty()) out["lastError"] = lastError_;
    return out;
}

} // namespace titans::media
