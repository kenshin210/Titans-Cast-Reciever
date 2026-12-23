#include "media/VideoDecoder.hpp"

#ifdef TITANS_HAVE_FFMPEG
extern "C" {
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
}
#endif

namespace titans::media {

VideoDecoder::~VideoDecoder() { close(); }

bool VideoDecoder::open(const std::string& codecName, FrameCallback callback) {
#ifdef TITANS_HAVE_FFMPEG
    close();
    callback_ = std::move(callback);
    const AVCodec* codec = avcodec_find_decoder_by_name(codecName.c_str());
    if (!codec) {
        if (codecName == "h264") codec = avcodec_find_decoder(AV_CODEC_ID_H264);
        else if (codecName == "vp8") codec = avcodec_find_decoder(AV_CODEC_ID_VP8);
        else if (codecName == "vp9") codec = avcodec_find_decoder(AV_CODEC_ID_VP9);
    }
    if (!codec) return false;
    AVCodecContext* context = avcodec_alloc_context3(codec);
    if (!context) return false;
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

void VideoDecoder::close() noexcept {
#ifdef TITANS_HAVE_FFMPEG
    if (swsContext_) {
        sws_freeContext(static_cast<SwsContext*>(swsContext_));
        swsContext_ = nullptr;
    }
    if (codecContext_) {
        AVCodecContext* context = static_cast<AVCodecContext*>(codecContext_);
        avcodec_free_context(&context);
        codecContext_ = nullptr;
    }
#endif
    callback_ = {};
}

bool VideoDecoder::decode(const std::uint8_t* data, std::size_t size) {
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
            SwsContext* sws = static_cast<SwsContext*>(
                sws_getContext(frame->width, frame->height,
                               static_cast<AVPixelFormat>(frame->format),
                               frame->width, frame->height, AV_PIX_FMT_RGB24,
                               SWS_BILINEAR, nullptr, nullptr, nullptr));
            if (sws) {
                std::vector<std::uint8_t> rgb(
                    static_cast<std::size_t>(frame->width) *
                    static_cast<std::size_t>(frame->height) * 3);
                std::uint8_t* dest[1] = {rgb.data()};
                int destLinesize[1] = {frame->width * 3};
                sws_scale(sws, frame->data, frame->linesize, 0, frame->height,
                          dest, destLinesize);
                sws_freeContext(sws);
                if (callback_) {
                    callback_({frame->width, frame->height, std::move(rgb)});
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
