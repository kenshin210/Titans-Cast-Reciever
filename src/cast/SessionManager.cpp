#include "cast/SessionManager.hpp"

namespace titans::cast {

SessionManager::SessionManager(bool allowTakeover) : allowTakeover_(allowTakeover) {}

std::optional<CastSession> SessionManager::startSession(
    const std::string& appId, const std::string& senderId) {
    if (appId.empty() || senderId.empty()) return std::nullopt;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!allowTakeover_) {
        for (const auto& [id, session] : sessions_) {
            (void)id;
            if (session.appId == appId) return std::nullopt;
        }
    }
    CastSession session;
    session.appId = appId;
    session.senderId = senderId;
    session.sessionId = "tcr-" + std::to_string(nextId_++);
    sessions_[session.sessionId] = session;
    return session;
}

bool SessionManager::endSession(const std::string& sessionId) {
    std::lock_guard<std::mutex> lock(mutex_);
    return sessions_.erase(sessionId) > 0;
}

std::optional<CastSession> SessionManager::findFirst() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (sessions_.empty()) return std::nullopt;
    return sessions_.begin()->second;
}

std::optional<CastSession> SessionManager::findBySessionId(
    const std::string& sessionId) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = sessions_.find(sessionId);
    if (it == sessions_.end()) return std::nullopt;
    return it->second;
}

std::size_t SessionManager::activeCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return sessions_.size();
}

std::vector<CastSession> SessionManager::findBySenderId(
    const std::string& senderId) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<CastSession> matches;
    for (const auto& [id, session] : sessions_) {
        (void)id;
        if (session.senderId == senderId) matches.push_back(session);
    }
    return matches;
}

std::size_t SessionManager::endSessionsBySenderId(const std::string& senderId) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::size_t removed = 0;
    for (auto it = sessions_.begin(); it != sessions_.end();) {
        if (it->second.senderId == senderId) {
            it = sessions_.erase(it);
            ++removed;
        } else {
            ++it;
        }
    }
    return removed;
}

} // namespace titans::cast
