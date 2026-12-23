#pragma once

#include <mutex>
#include <vector>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>

namespace titans::cast {

struct CastSession {
    std::string sessionId;
    std::string appId;
    std::string senderId;
};

class SessionManager {
public:
    explicit SessionManager(bool allowTakeover = true);
    std::optional<CastSession> startSession(const std::string& appId,
                                            const std::string& senderId);
    bool endSession(const std::string& sessionId);
    [[nodiscard]] std::optional<CastSession> findBySessionId(
        const std::string& sessionId) const;
    [[nodiscard]] std::optional<CastSession> findFirst() const;
    [[nodiscard]] std::vector<CastSession> findBySenderId(
        const std::string& senderId) const;
    std::size_t endSessionsBySenderId(const std::string& senderId);
    [[nodiscard]] std::size_t activeCount() const;

private:
    bool allowTakeover_;
    mutable std::mutex mutex_;
    std::unordered_map<std::string, CastSession> sessions_;
    std::uint64_t nextId_ = 1;
};

} // namespace titans::cast
