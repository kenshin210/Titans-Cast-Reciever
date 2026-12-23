#include "core/StateMachine.hpp"

#include <algorithm>
#include <cctype>

namespace titans::core {

std::string toString(ReceiverState state) {
    switch (state) {
        case ReceiverState::Stopped:           return "stopped";
        case ReceiverState::Starting:          return "starting";
        case ReceiverState::Discoverable:      return "discoverable";
        case ReceiverState::Connecting:        return "connecting";
        case ReceiverState::Authenticating:    return "authenticating";
        case ReceiverState::SessionReady:      return "session_ready";
        case ReceiverState::Streaming:         return "streaming";
        case ReceiverState::Stopping:          return "stopping";
        case ReceiverState::Error:             return "error";
        case ReceiverState::Recovering:        return "recovering";
        case ReceiverState::WaitingForNetwork: return "waiting_for_network";
    }
    return "unknown";
}

std::optional<ReceiverState> parseReceiverState(std::string_view text) {
    std::string lower(text);
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    if (lower == "stopped") return ReceiverState::Stopped;
    if (lower == "starting") return ReceiverState::Starting;
    if (lower == "discoverable") return ReceiverState::Discoverable;
    if (lower == "connecting") return ReceiverState::Connecting;
    if (lower == "authenticating") return ReceiverState::Authenticating;
    if (lower == "session_ready") return ReceiverState::SessionReady;
    if (lower == "streaming") return ReceiverState::Streaming;
    if (lower == "stopping") return ReceiverState::Stopping;
    if (lower == "error") return ReceiverState::Error;
    if (lower == "recovering") return ReceiverState::Recovering;
    if (lower == "waiting_for_network") return ReceiverState::WaitingForNetwork;
    return std::nullopt;
}

StateMachine::StateMachine(StateTimeouts timeouts)
    : timeouts_(timeouts), enteredStateAt_(Clock::now()) {}

ReceiverState StateMachine::state() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return currentState_;
}

bool StateMachine::isTransitionAllowed(ReceiverState from, ReceiverState to) const noexcept {
    if (from == to) {
        return false;
    }

    switch (from) {
        case ReceiverState::Stopped:
            return to == ReceiverState::Starting;

        case ReceiverState::Starting:
            return to == ReceiverState::Discoverable ||
                   to == ReceiverState::WaitingForNetwork ||
                   to == ReceiverState::Stopping ||
                   to == ReceiverState::Error;

        case ReceiverState::WaitingForNetwork:
            return to == ReceiverState::Discoverable ||
                   to == ReceiverState::Recovering ||
                   to == ReceiverState::Stopping ||
                   to == ReceiverState::Error;

        case ReceiverState::Discoverable:
            return to == ReceiverState::Connecting ||
                   to == ReceiverState::WaitingForNetwork ||
                   to == ReceiverState::Stopping ||
                   to == ReceiverState::Recovering ||
                   to == ReceiverState::Error;

        case ReceiverState::Connecting:
            return to == ReceiverState::Authenticating ||
                   to == ReceiverState::Discoverable ||
                   to == ReceiverState::WaitingForNetwork ||
                   to == ReceiverState::Stopping ||
                   to == ReceiverState::Recovering ||
                   to == ReceiverState::Error;

        case ReceiverState::Authenticating:
            return to == ReceiverState::SessionReady ||
                   to == ReceiverState::Discoverable ||
                   to == ReceiverState::Stopping ||
                   to == ReceiverState::Recovering ||
                   to == ReceiverState::Error;

        case ReceiverState::SessionReady:
            return to == ReceiverState::Streaming ||
                   to == ReceiverState::Discoverable ||
                   to == ReceiverState::WaitingForNetwork ||
                   to == ReceiverState::Stopping ||
                   to == ReceiverState::Recovering ||
                   to == ReceiverState::Error;

        case ReceiverState::Streaming:
            return to == ReceiverState::SessionReady ||
                   to == ReceiverState::Discoverable ||
                   to == ReceiverState::WaitingForNetwork ||
                   to == ReceiverState::Stopping ||
                   to == ReceiverState::Recovering ||
                   to == ReceiverState::Error;

        case ReceiverState::Stopping:
            return to == ReceiverState::Stopped ||
                   to == ReceiverState::Error;

        case ReceiverState::Recovering:
            return to == ReceiverState::Discoverable ||
                   to == ReceiverState::WaitingForNetwork ||
                   to == ReceiverState::Stopping ||
                   to == ReceiverState::Error;

        case ReceiverState::Error:
            return to == ReceiverState::Recovering ||
                   to == ReceiverState::Stopping ||
                   to == ReceiverState::Stopped;
    }
    return false;
}

bool StateMachine::canStartStream() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return currentState_ == ReceiverState::SessionReady &&
           activeSessionId_.has_value() &&
           !activeSessionId_->empty();
}

void StateMachine::setActiveSessionId(std::string sessionId) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (sessionId.empty()) {
        activeSessionId_.reset();
    } else {
        activeSessionId_ = std::move(sessionId);
    }
}

void StateMachine::clearActiveSession() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    activeSessionId_.reset();
}

std::optional<std::string> StateMachine::activeSessionId() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return activeSessionId_;
}

bool StateMachine::requiresCleanupLocked(ReceiverState from, ReceiverState to) const noexcept {
    const bool leavingActiveSession =
        (from == ReceiverState::Connecting ||
         from == ReceiverState::Authenticating ||
         from == ReceiverState::SessionReady ||
         from == ReceiverState::Streaming);

    const bool enteringResetState =
        (to == ReceiverState::Discoverable ||
         to == ReceiverState::Stopping ||
         to == ReceiverState::Stopped ||
         to == ReceiverState::Recovering ||
         to == ReceiverState::WaitingForNetwork ||
         to == ReceiverState::Error);

    return leavingActiveSession && enteringResetState;
}

TransitionResult StateMachine::transitionTo(ReceiverState next, const std::string& reason) {
    TransitionCallback transitionCb;
    CleanupCallback cleanupCb;
    ReceiverState previous = ReceiverState::Stopped;
    bool runCleanup = false;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        previous = currentState_;

        if (!isTransitionAllowed(previous, next)) {
            return TransitionResult{
                false,
                previous,
                previous,
                "Invalid state transition from '" + toString(previous) + "' to '" + toString(next) + "'"
            };
        }

        // Section 6 invariant: A stream must not start when stopped or without a valid session.
        if (next == ReceiverState::Streaming) {
            if (!activeSessionId_.has_value() || activeSessionId_->empty()) {
                return TransitionResult{
                    false,
                    previous,
                    previous,
                    "Cannot transition to 'streaming' without a valid active session"
                };
            }
        }

        runCleanup = requiresCleanupLocked(previous, next);
        if (runCleanup) {
            activeSessionId_.reset();
        }
        if (next == ReceiverState::Error) {
            lastError_ = reason.empty() ? "unspecified error" : reason;
        } else if (next == ReceiverState::Discoverable || next == ReceiverState::Stopped) {
            if (previous == ReceiverState::Recovering) {
                lastError_.clear();
            }
        }

        currentState_ = next;
        enteredStateAt_ = Clock::now();
        history_.push_back(TransitionRecord{previous, next, reason, enteredStateAt_});
        if (history_.size() > kMaxHistory) {
            history_.pop_front();
        }

        transitionCb = onTransition_;
        cleanupCb = onCleanup_;
    }

    if (runCleanup && cleanupCb) {
        cleanupCb(previous, next);
    }
    if (transitionCb) {
        transitionCb(previous, next, reason);
    }

    return TransitionResult{true, previous, next, ""};
}

TransitionResult StateMachine::cancelActiveOperation(const std::string& reason) {
    const ReceiverState cur = state();
    switch (cur) {
        case ReceiverState::Connecting:
        case ReceiverState::Authenticating:
        case ReceiverState::SessionReady:
        case ReceiverState::Streaming:
            return transitionTo(ReceiverState::Discoverable, reason);
        case ReceiverState::Starting:
        case ReceiverState::WaitingForNetwork:
        case ReceiverState::Recovering:
            return transitionTo(ReceiverState::Stopping, reason);
        default:
            return TransitionResult{
                false,
                cur,
                cur,
                "No cancellable active operation in state '" + toString(cur) + "'"
            };
    }
}

std::optional<std::chrono::milliseconds> StateMachine::timeoutForLocked(ReceiverState state) const noexcept {
    switch (state) {
        case ReceiverState::Starting:       return timeouts_.starting;
        case ReceiverState::Connecting:     return timeouts_.connecting;
        case ReceiverState::Authenticating: return timeouts_.authenticating;
        case ReceiverState::Stopping:       return timeouts_.stopping;
        case ReceiverState::Recovering:     return timeouts_.recovering;
        default:                            return std::nullopt;
    }
}

TransitionResult StateMachine::checkTimeout(Clock::time_point now) {
    ReceiverState cur = ReceiverState::Stopped;
    ReceiverState target = ReceiverState::Error;
    bool timedOut = false;
    std::string reason;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        cur = currentState_;
        const auto limit = timeoutForLocked(cur);
        if (!limit.has_value()) {
            return TransitionResult{false, cur, cur, ""};
        }
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - enteredStateAt_);
        if (elapsed < *limit) {
            return TransitionResult{false, cur, cur, ""};
        }
        timedOut = true;
        reason = "Timeout in state '" + toString(cur) + "' after " + std::to_string(elapsed.count()) + "ms";
        if (cur == ReceiverState::Connecting || cur == ReceiverState::Authenticating) {
            target = ReceiverState::Discoverable;
        } else {
            target = ReceiverState::Error;
        }
    }

    if (timedOut) {
        return transitionTo(target, reason);
    }
    return TransitionResult{false, cur, cur, ""};
}

void StateMachine::setTransitionCallback(TransitionCallback callback) {
    std::lock_guard<std::mutex> lock(mutex_);
    onTransition_ = std::move(callback);
}

void StateMachine::setCleanupCallback(CleanupCallback callback) {
    std::lock_guard<std::mutex> lock(mutex_);
    onCleanup_ = std::move(callback);
}

std::chrono::milliseconds StateMachine::timeInCurrentState(Clock::time_point now) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return std::chrono::duration_cast<std::chrono::milliseconds>(now - enteredStateAt_);
}

std::optional<std::chrono::milliseconds> StateMachine::currentStateTimeout() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return timeoutForLocked(currentState_);
}

std::deque<TransitionRecord> StateMachine::history() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return history_;
}

std::string StateMachine::lastError() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return lastError_;
}

} // namespace titans::core
