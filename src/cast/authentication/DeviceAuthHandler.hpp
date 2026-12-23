#pragma once

#include "cast/wire/CastMessage.hpp"

#include <string>

namespace titans::cast {

class DeviceAuthHandler {
public:
    static constexpr const char* kNamespace =
        "urn:x-cast:com.google.cast.tp.deviceauth";

    bool isAuthMessage(const CastMessage& message) const noexcept;
    bool verifyPayload(const CastMessage& message) const noexcept;
};

} // namespace titans::cast
