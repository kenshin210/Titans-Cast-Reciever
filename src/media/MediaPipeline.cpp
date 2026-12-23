#include "media/MediaPipeline.hpp"

namespace titans::media {

bool MediaPipeline::start(bool enableVideo, bool enableAudio,
                          bool fullscreen, int displayIndex,
                          const std::string& audioDevice) {
    stop();
    bool videoOpened = false;
    bool audioOpened = false;
    if (enableVideo) {
        videoOpened = videoRenderer_.open(fullscreen, displayIndex) &&
                      videoDecoder_.open("h264",
                         [this](const DecodedVideoFrame& frame) {
                             videoRenderer_.render(frame);
                         });
    }
    if (enableAudio) {
        audioOpened = audioOutput_.open(audioDevice) &&
                      audioDecoder_.open("opus",
                         [this](const DecodedAudioFrame& frame) {
                             audioOutput_.write(frame);
                         });
    }
    running_.store(enableVideo ? videoOpened : audioOpened);
    return running_;
}

void MediaPipeline::stop() noexcept {
    running_.store(false);
    videoDecoder_.close();
    audioDecoder_.close();
    videoRenderer_.close();
    audioOutput_.close();
}

bool MediaPipeline::isRunning() const noexcept { return running_; }

bool MediaPipeline::feedVideo(const std::uint8_t* data, std::size_t size) {
    return running_ && videoDecoder_.decode(data, size);
}

bool MediaPipeline::feedAudio(const std::uint8_t* data, std::size_t size) {
    return running_ && audioDecoder_.decode(data, size);
}

} // namespace titans::media
