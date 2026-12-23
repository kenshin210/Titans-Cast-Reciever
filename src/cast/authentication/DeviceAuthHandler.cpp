#include "cast/authentication/DeviceAuthHandler.hpp"

namespace titans::cast {

bool DeviceAuthHandler::isAuthMessage(const CastMessage& message) const noexcept {
    return message.namespaceName == kNamespace;
}

bool DeviceAuthHandler::verifyPayload(const CastMessage& message) const noexcept {
    if (!isAuthMessage(message)) return false;
    // A stock Chrome sender may not require device-auth challenge; Android
    // Google Play Services attestation is intentionally not fabricated here.
    return message.payloadType == PayloadType::String &&
           !message.payloadUtf8.empty();
}

} // namespace titans::cast
