#pragma once

#include "media/AudioDecoder.hpp"
#include "media/AudioOutput.hpp"
#include "media/VideoDecoder.hpp"
#include "media/VideoRenderer.hpp"

#include <atomic>
#include <string>

namespace titans::media {

class MediaPipeline {
public:
    bool start(bool enableVideo, bool enableAudio,
               bool fullscreen, int displayIndex,
               const std::string& audioDevice);
    void stop() noexcept;
    [[nodiscard]] bool isRunning() const noexcept;

    bool feedVideo(const std::uint8_t* data, std::size_t size);
    bool feedAudio(const std::uint8_t* data, std::size_t size);

private:
    VideoDecoder videoDecoder_;
    AudioDecoder audioDecoder_;
    VideoRenderer videoRenderer_;
    AudioOutput audioOutput_;
    std::atomic_bool running_{false};
};

} // namespace titans::media
