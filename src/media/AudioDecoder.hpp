#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace titans::media {

struct DecodedAudioFrame {
    std::vector<std::uint8_t> pcmS16le;
};

class AudioDecoder {
public:
    using FrameCallback = std::function<void(const DecodedAudioFrame&)>;
    ~AudioDecoder();
    bool open(const std::string& codecName = "opus",
              FrameCallback callback = {});
    void close() noexcept;
    bool decode(const std::uint8_t* data, std::size_t size);

private:
    void* codecContext_ = nullptr;
    void* swrContext_ = nullptr;
    FrameCallback callback_;
};

} // namespace titans::media
