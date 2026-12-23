#pragma once

#include "utilities/Json.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace titans::cast {

enum class PayloadType : int { String = 0, Binary = 1 };

struct CastMessage {
    std::string protocolVersion = "1";
    std::string sourceId;
    std::string destinationId;
    std::string namespaceName;
    PayloadType payloadType = PayloadType::String;
    std::string payloadUtf8;
    std::vector<std::uint8_t> payloadBinary;

    [[nodiscard]] std::vector<std::uint8_t> encode() const;
    [[nodiscard]] static std::optional<CastMessage> decode(const std::uint8_t* data, std::size_t size);
    [[nodiscard]] util::Json jsonPayload() const;
};

class CastFrameCodec {
public:
    void append(const std::uint8_t* data, std::size_t size);
    [[nodiscard]] std::vector<CastMessage> drainMessages();
    void reset() noexcept;

private:
    std::vector<std::uint8_t> buffer_;
};

} // namespace titans::cast
