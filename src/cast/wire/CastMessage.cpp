#include "cast/wire/CastMessage.hpp"

#include <cstring>
#include <limits>

namespace titans::cast {

namespace {

void appendVarint(std::vector<std::uint8_t>& out, std::uint64_t value) {
    while (value >= 0x80) {
        out.push_back(static_cast<std::uint8_t>((value & 0x7f) | 0x80));
        value >>= 7;
    }
    out.push_back(static_cast<std::uint8_t>(value));
}

void appendField(std::vector<std::uint8_t>& out, std::uint32_t number,
                 const std::string& value) {
    appendVarint(out, (static_cast<std::uint64_t>(number) << 3) | 2);
    appendVarint(out, value.size());
    out.insert(out.end(), value.begin(), value.end());
}

bool readVarint(const std::uint8_t* data, std::size_t size, std::size_t& pos,
                std::uint64_t& value) {
    value = 0;
    for (unsigned int i = 0; i < 10 && pos < size; ++i) {
        std::uint8_t byte = data[pos++];
        value |= static_cast<std::uint64_t>(byte & 0x7f) << (7 * i);
        if ((byte & 0x80) == 0) return true;
    }
    return false;
}

} // namespace

std::vector<std::uint8_t> CastMessage::encode() const {
    std::vector<std::uint8_t> body;
    appendField(body, 1, protocolVersion);
    appendField(body, 2, sourceId);
    appendField(body, 3, destinationId);
    appendField(body, 4, namespaceName);
    appendVarint(body, (static_cast<std::uint64_t>(5) << 3) | 0);
    appendVarint(body, payloadType == PayloadType::String ? 0 : 1);
    if (payloadType == PayloadType::String) appendField(body, 6, payloadUtf8);
    else {
        appendVarint(body, (static_cast<std::uint64_t>(7) << 3) | 2);
        appendVarint(body, payloadBinary.size());
        body.insert(body.end(), payloadBinary.begin(), payloadBinary.end());
    }

    std::vector<std::uint8_t> framed(4 + body.size());
    const std::uint32_t length = static_cast<std::uint32_t>(body.size());
    framed[0] = static_cast<std::uint8_t>((length >> 24) & 0xff);
    framed[1] = static_cast<std::uint8_t>((length >> 16) & 0xff);
    framed[2] = static_cast<std::uint8_t>((length >> 8) & 0xff);
    framed[3] = static_cast<std::uint8_t>(length & 0xff);
    std::memcpy(framed.data() + 4, body.data(), body.size());
    return framed;
}

std::optional<CastMessage> CastMessage::decode(const std::uint8_t* data, std::size_t size) {
    if (!data || size < 4) return std::nullopt;
    std::uint32_t length = (static_cast<std::uint32_t>(data[0]) << 24) |
                           (static_cast<std::uint32_t>(data[1]) << 16) |
                           (static_cast<std::uint32_t>(data[2]) << 8) |
                           static_cast<std::uint32_t>(data[3]);
    if (length != size - 4 || length > 16 * 1024 * 1024) return std::nullopt;

    CastMessage message;
    std::size_t pos = 4;
    while (pos < size) {
        std::uint64_t key = 0;
        if (!readVarint(data, size, pos, key)) return std::nullopt;
        std::uint32_t number = static_cast<std::uint32_t>(key >> 3);
        std::uint32_t wire = static_cast<std::uint32_t>(key & 7);
        if (wire == 0) {
            std::uint64_t value = 0;
            if (!readVarint(data, size, pos, value)) return std::nullopt;
            if (number == 5) message.payloadType = value == 1 ? PayloadType::Binary : PayloadType::String;
        } else if (wire == 2) {
            std::uint64_t len = 0;
            if (!readVarint(data, size, pos, len) || pos + len > size) return std::nullopt;
            std::string value(reinterpret_cast<const char*>(data + pos),
                              static_cast<std::size_t>(len));
            pos += static_cast<std::size_t>(len);
            if (number == 1) message.protocolVersion = std::move(value);
            else if (number == 2) message.sourceId = std::move(value);
            else if (number == 3) message.destinationId = std::move(value);
            else if (number == 4) message.namespaceName = std::move(value);
            else if (number == 6) message.payloadUtf8 = std::move(value);
            else if (number == 7) message.payloadBinary.assign(
                reinterpret_cast<const std::uint8_t*>(value.data()),
                reinterpret_cast<const std::uint8_t*>(value.data()) + value.size());
        } else {
            return std::nullopt;
        }
    }
    return message;
}

util::Json CastMessage::jsonPayload() const {
    std::string error;
    auto parsed = util::Json::tryParse(payloadUtf8, &error);
    if (!parsed) return util::Json::object();
    return *parsed;
}

void CastFrameCodec::append(const std::uint8_t* data, std::size_t size) {
    buffer_.insert(buffer_.end(), data, data + size);
}

std::vector<CastMessage> CastFrameCodec::drainMessages() {
    std::vector<CastMessage> messages;
    while (buffer_.size() >= 4) {
        std::uint32_t length = (static_cast<std::uint32_t>(buffer_[0]) << 24) |
                               (static_cast<std::uint32_t>(buffer_[1]) << 16) |
                               (static_cast<std::uint32_t>(buffer_[2]) << 8) |
                               static_cast<std::uint32_t>(buffer_[3]);
        if (length > 16 * 1024 * 1024) { buffer_.clear(); break; }
        if (buffer_.size() < 4u + length) break;
        if (auto message = CastMessage::decode(buffer_.data(), 4u + length)) {
            messages.push_back(std::move(*message));
        }
        buffer_.erase(buffer_.begin(), buffer_.begin() + 4 + length);
    }
    return messages;
}

void CastFrameCodec::reset() noexcept { buffer_.clear(); }

} // namespace titans::cast
