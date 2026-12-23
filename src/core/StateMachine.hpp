#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace titans::core {

enum class ReceiverState {
    Stopped,
    Starting,
    Discoverable,
    Connecting,
    Authenticating,
    SessionReady,
    Streaming,
    Stopping,
    Error,
    Recovering,
    WaitingForNetwork
};

[[nodiscard]] std::string toString(ReceiverState state);
[[nodiscard]] std::optional<ReceiverState> parseReceiverState(std::string_view text);

struct TransitionRecord {
    ReceiverState from = ReceiverState::Stopped;
    ReceiverState to = ReceiverState::Stopped;
    std::string reason;
    std::chrono::steady_clock::time_point timestamp;
};

struct TransitionResult {
    bool ok = false;
    ReceiverState previousState = ReceiverState::Stopped;
    ReceiverState currentState = ReceiverState::Stopped;
    std::string errorMessage;
};

struct StateTimeouts {
    std::chrono::milliseconds starting{10000};
    std::chrono::milliseconds connecting{10000};
    std::chrono::milliseconds authenticating{10000};
    std::chrono::milliseconds stopping{8000};
    std::chrono::milliseconds recovering{15000};
};

class StateMachine {
public:
    using Clock = std::chrono::steady_clock;
    using TransitionCallback = std::function<void(ReceiverState from, ReceiverState to, const std::string& reason)>;
    using CleanupCallback = std::function<void(ReceiverState exitingState, ReceiverState targetState)>;

    explicit StateMachine(StateTimeouts timeouts = {});

    [[nodiscard]] ReceiverState state() const noexcept;
    [[nodiscard]] bool isTransitionAllowed(ReceiverState from, ReceiverState to) const noexcept;
    [[nodiscard]] bool canStartStream() const noexcept;

    void setActiveSessionId(std::string sessionId);
    void clearActiveSession() noexcept;
    [[nodiscard]] std::optional<std::string> activeSessionId() const;

    TransitionResult transitionTo(ReceiverState next, const std::string& reason = "");
    TransitionResult cancelActiveOperation(const std::string& reason = "cancelled");
    TransitionResult checkTimeout(Clock::time_point now = Clock::now());

    void setTransitionCallback(TransitionCallback callback);
    void setCleanupCallback(CleanupCallback callback);

    [[nodiscard]] std::chrono::milliseconds timeInCurrentState(Clock::time_point now = Clock::now()) const;
    [[nodiscard]] std::optional<std::chrono::milliseconds> currentStateTimeout() const noexcept;
    [[nodiscard]] std::deque<TransitionRecord> history() const;
    [[nodiscard]] std::string lastError() const;

private:
    static constexpr std::size_t kMaxHistory = 64;

    [[nodiscard]] std::optional<std::chrono::milliseconds> timeoutForLocked(ReceiverState state) const noexcept;
    [[nodiscard]] bool requiresCleanupLocked(ReceiverState from, ReceiverState to) const noexcept;

    mutable std::mutex mutex_;
    StateTimeouts timeouts_;
    ReceiverState currentState_ = ReceiverState::Stopped;
    Clock::time_point enteredStateAt_ = Clock::now();
    std::optional<std::string> activeSessionId_;
    std::string lastError_;
    std::deque<TransitionRecord> history_;
    TransitionCallback onTransition_;
    CleanupCallback onCleanup_;
};

} // namespace titans::core
