#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace titans::media {

struct DecodedVideoFrame {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgb24;
};

class VideoDecoder {
public:
    using FrameCallback = std::function<void(const DecodedVideoFrame&)>;
    ~VideoDecoder();

    bool open(const std::string& codecName = "h264",
              FrameCallback callback = {});
    void close() noexcept;
    bool decode(const std::uint8_t* data, std::size_t size);

private:
    void* codecContext_ = nullptr;
    void* swsContext_ = nullptr;
    FrameCallback callback_;
};

} // namespace titans::media
