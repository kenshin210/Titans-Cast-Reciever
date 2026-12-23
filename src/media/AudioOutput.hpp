#pragma once

#include "media/AudioDecoder.hpp"

#include <string>

namespace titans::media {

class AudioOutput {
public:
    ~AudioOutput();
    bool open(const std::string& device = "default");
    void close() noexcept;
    bool write(const DecodedAudioFrame& frame);
    [[nodiscard]] bool isOpen() const noexcept;

private:
    void* stream_ = nullptr;
};

} // namespace titans::media
