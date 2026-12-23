#pragma once

#include "media/VideoDecoder.hpp"

#include <cstdint>

namespace titans::media {

class VideoRenderer {
public:
    ~VideoRenderer();
    bool open(bool fullscreen = true, int displayIndex = 0);
    void close() noexcept;
    bool render(const DecodedVideoFrame& frame);
    [[nodiscard]] bool isOpen() const noexcept;

private:
    void* window_ = nullptr;
    void* renderer_ = nullptr;
    void* texture_ = nullptr;
};

} // namespace titans::media
