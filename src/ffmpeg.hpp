#pragma once

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/imgutils.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <memory>
#include <stdexcept>
#include <string>

namespace Gorilla::Media
{
    template<typename T, auto destroy>
    struct Delete
    {
        void operator()(T* value) const { destroy(&value); }
    };

    using Codec = std::unique_ptr<AVCodecContext, Delete<AVCodecContext, avcodec_free_context>>;
    using Packet = std::unique_ptr<AVPacket, Delete<AVPacket, av_packet_free>>;
    using AvFrame = std::unique_ptr<AVFrame, Delete<AVFrame, av_frame_free>>;
    using Resampler = std::unique_ptr<SwrContext, Delete<SwrContext, swr_free>>;
    using Scaler = std::unique_ptr<SwsContext, decltype(&sws_freeContext)>;

    constexpr AVRational microseconds_base{1, AV_TIME_BASE};

    inline void check(int32_t result, const char* action)
    {
        if (result >= 0)
            return;
        char error[AV_ERROR_MAX_STRING_SIZE];
        av_strerror(result, error, sizeof(error));
        throw std::runtime_error(std::string(action) + " (" + error + ")");
    }
}
