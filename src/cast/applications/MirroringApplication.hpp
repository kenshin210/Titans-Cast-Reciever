#pragma once

#include "cast/wire/CastMessage.hpp"
#include "utilities/Json.hpp"

#include <string>

namespace titans::cast {

class MirroringApplication {
public:
    static constexpr const char* kAppId = "0F5096E8";
    static constexpr const char* kNamespace =
        "urn:x-cast:com.google.cast.webrtc";

    bool supportsOffer(const CastMessage& message) const noexcept;
    util::Json createAnswer(const util::Json& offer) const;
};

} // namespace titans::cast
