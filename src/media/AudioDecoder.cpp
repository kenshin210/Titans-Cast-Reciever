#include "media/AudioDecoder.hpp"

#ifdef TITANS_HAVE_FFMPEG
extern "C" {
#include <libavcodec/avcodec.h>
#include <libswresample/swresample.h>
}
#endif

namespace titans::media {

AudioDecoder::~AudioDecoder() { close(); }

bool AudioDecoder::open(const std::string& codecName, FrameCallback callback) {
#ifdef TITANS_HAVE_FFMPEG
    close();
    callback_ = std::move(callback);
    const AVCodec* codec = avcodec_find_decoder_by_name(codecName.c_str());
    if (!codec) {
        if (codecName == "opus") codec = avcodec_find_decoder(AV_CODEC_ID_OPUS);
        else if (codecName == "aac") codec = avcodec_find_decoder(AV_CODEC_ID_AAC);
    }
    if (!codec) return false;
    AVCodecContext* context = avcodec_alloc_context3(codec);
    if (!context) return false;
    if (codecName == "opus") {
        context->sample_rate = 48000;
        context->ch_layout = AV_CHANNEL_LAYOUT_STEREO;
    }
    if (avcodec_open2(context, codec, nullptr) < 0) {
        avcodec_free_context(&context);
        return false;
    }
    codecContext_ = context;
    return true;
#else
    (void)codecName;
    callback_ = std::move(callback);
    return false;
#endif
}

void AudioDecoder::close() noexcept {
#ifdef TITANS_HAVE_FFMPEG
    if (swrContext_) {
        swr_free(reinterpret_cast<SwrContext**>(&swrContext_));
        swrContext_ = nullptr;
    }
    if (codecContext_) {
        AVCodecContext* context = static_cast<AVCodecContext*>(codecContext_);
        avcodec_free_context(&context);
        codecContext_ = nullptr;
    }
#endif
    callback_ = {};
}

bool AudioDecoder::decode(const std::uint8_t* data, std::size_t size) {
#ifdef TITANS_HAVE_FFMPEG
    if (!codecContext_ || !data || size == 0) return false;
    AVCodecContext* context = static_cast<AVCodecContext*>(codecContext_);
    AVPacket* packet = av_packet_alloc();
    if (!packet) return false;
    packet->data = const_cast<std::uint8_t*>(data);
    packet->size = static_cast<int>(size);
    bool ok = avcodec_send_packet(context, packet) >= 0;
    if (ok) {
        AVFrame* frame = av_frame_alloc();
        while (frame && avcodec_receive_frame(context, frame) >= 0) {
            SwrContext* swr = static_cast<SwrContext*>(swrContext_);
            if (!swr) {
                AVChannelLayout chLayout = AV_CHANNEL_LAYOUT_STEREO;
                if (swr_alloc_set_opts2(&swr,
                                        &chLayout,
                                        AV_SAMPLE_FMT_S16,
                                        48000,
                                        &frame->ch_layout,
                                        static_cast<AVSampleFormat>(frame->format),
                                        frame->sample_rate,
                                        0, nullptr) >= 0) {
                    if (swr_init(swr) < 0) {
                        swr_free(&swr);
                        swr = nullptr;
                    } else {
                        swrContext_ = swr;
                    }
                }
            }
            if (swr) {
                int outputSamples = swr_get_out_samples(swr, frame->nb_samples);
                std::vector<std::uint8_t> pcm(
                    static_cast<std::size_t>(outputSamples) * 2 * sizeof(std::int16_t));
                std::uint8_t* output[1] = {pcm.data()};
                int converted = swr_convert(swr, output, outputSamples,
                                             const_cast<const std::uint8_t**>(frame->extended_data),
                                             frame->nb_samples);
                if (converted > 0) {
                    pcm.resize(static_cast<std::size_t>(converted) * 2 * sizeof(std::int16_t));
                    if (callback_) callback_({std::move(pcm)});
                }
            }
        }
        av_frame_free(&frame);
    }
    av_packet_free(&packet);
    return ok;
#else
    (void)data;
    (void)size;
    return false;
#endif
}

} // namespace titans::media
