#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <variant>

namespace titans::core {

enum class ReceiverState;

struct ReceiverStartedEvent {
    std::string receiverName;
    std::string bindInterface;
    std::uint16_t castPort = 8009;
};

struct ReceiverStoppedEvent {
    std::string reason;
};

struct StateChangedEvent {
    ReceiverState fromState;
    ReceiverState toState;
    std::string reason;
};

struct ClientConnectedEvent {
    std::string clientId;
    std::string remoteAddress;
};

struct AuthenticationSucceededEvent {
    std::string clientId;
    std::string senderName;
};

struct AuthenticationFailedEvent {
    std::string clientId;
    std::string reason;
};

struct SessionStartedEvent {
    std::string sessionId;
    std::string appId;
    std::string senderId;
};

struct SessionEndedEvent {
    std::string sessionId;
    std::string reason;
};

struct StreamStartedEvent {
    std::string sessionId;
    std::string videoCodec;
    std::string audioCodec;
    int width = 0;
    int height = 0;
    int frameRate = 0;
};

struct StreamEndedEvent {
    std::string sessionId;
    std::string reason;
};

struct ClientDisconnectedEvent {
    std::string clientId;
    std::string reason;
};

struct ReceiverErrorEvent {
    std::string subsystem;
    std::string code;
    std::string message;
    bool recoverable = true;
};

using EventPayload = std::variant<
    ReceiverStartedEvent,
    ReceiverStoppedEvent,
    StateChangedEvent,
    ClientConnectedEvent,
    AuthenticationSucceededEvent,
    AuthenticationFailedEvent,
    SessionStartedEvent,
    SessionEndedEvent,
    StreamStartedEvent,
    StreamEndedEvent,
    ClientDisconnectedEvent,
    ReceiverErrorEvent>;

struct EventEnvelope {
    std::uint64_t sequenceNumber = 0;
    std::chrono::steady_clock::time_point timestamp = std::chrono::steady_clock::now();
    EventPayload payload;
};

[[nodiscard]] std::string eventTypeName(const EventPayload& payload);

} // namespace titans::core
