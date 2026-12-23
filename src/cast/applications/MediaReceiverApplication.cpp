#include "cast/applications/MediaReceiverApplication.hpp"

namespace titans::cast {

bool MediaReceiverApplication::handles(const CastMessage& message) const noexcept {
    return message.namespaceName == kNamespace &&
           message.payloadType == PayloadType::String;
}

} // namespace titans::cast
