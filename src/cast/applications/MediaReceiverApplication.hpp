#pragma once

#include "cast/wire/CastMessage.hpp"

namespace titans::cast {

class MediaReceiverApplication {
public:
    static constexpr const char* kAppId = "CC1AD845";
    static constexpr const char* kNamespace =
        "urn:x-cast:com.google.cast.media";

    bool handles(const CastMessage& message) const noexcept;
};

} // namespace titans::cast
