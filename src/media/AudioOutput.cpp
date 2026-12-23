#include "media/AudioOutput.hpp"

#ifdef TITANS_HAVE_PULSE
#include <pulse/simple.h>
#include <pulse/error.h>
#endif

namespace titans::media {

AudioOutput::~AudioOutput() { close(); }

bool AudioOutput::open(const std::string& device) {
#ifdef TITANS_HAVE_PULSE
    pa_sample_spec spec{};
    spec.format = PA_SAMPLE_S16LE;
    spec.rate = 48000;
    spec.channels = 2;
    int error = 0;
    pa_simple* stream = pa_simple_new(
        nullptr, "Titans Cast", PA_STREAM_PLAYBACK,
        device == "default" ? nullptr : device.c_str(),
        "Cast audio", &spec, nullptr, nullptr, &error);
    if (!stream) return false;
    stream_ = stream;
    return true;
#else
    (void)device;
    return false;
#endif
}

void AudioOutput::close() noexcept {
#ifdef TITANS_HAVE_PULSE
    if (stream_) {
        int error = 0;
        pa_simple_flush(static_cast<pa_simple*>(stream_), &error);
        pa_simple_free(static_cast<pa_simple*>(stream_));
    }
#endif
    stream_ = nullptr;
}

bool AudioOutput::write(const DecodedAudioFrame& frame) {
#ifdef TITANS_HAVE_PULSE
    if (!stream_ || frame.pcmS16le.empty()) return false;
    int error = 0;
    return pa_simple_write(static_cast<pa_simple*>(stream_),
                           frame.pcmS16le.data(),
                           frame.pcmS16le.size(), &error) >= 0;
#else
    (void)frame;
    return false;
#endif
}

bool AudioOutput::isOpen() const noexcept { return stream_ != nullptr; }

} // namespace titans::media
