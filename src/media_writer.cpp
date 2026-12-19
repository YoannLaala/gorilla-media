#include "media.hpp"
#include "ffmpeg.hpp"

#include <cstring>
#include <limits>

namespace Gorilla::Media
{
    struct MediaWriter::State
    {
        AVFormatContext* format = nullptr;
        Codec video;
        Codec audio;
        AVStream* video_stream = nullptr;
        AVStream* audio_stream = nullptr;
        Packet packet{av_packet_alloc()};
        Scaler scaler{nullptr, &sws_freeContext};
        int64_t last_video = -1;
        int64_t next_audio = 0;
        bool finished = false;

        ~State()
        {
            if (format)
            {
                if (format->pb)
                    avio_closep(&format->pb);
                avformat_free_context(format);
            }
        }

        Codec encoder(AVCodecID id)
        {
            const auto* implementation = avcodec_find_encoder(id);
            if (!implementation)
                throw std::runtime_error("Requested FFmpeg encoder is unavailable");
            Codec context(avcodec_alloc_context3(implementation));
            if (!context)
                throw std::bad_alloc();
            context->thread_count = 2;
            if (format->oformat->flags & AVFMT_GLOBALHEADER)
                context->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
            return context;
        }

        AVStream* output(AVCodecContext& context)
        {
            check(avcodec_open2(&context, context.codec, nullptr), "Could not open media encoder");
            auto* stream = avformat_new_stream(format, nullptr);
            if (!stream)
                throw std::bad_alloc();
            stream->time_base = context.time_base;
            check(avcodec_parameters_from_context(stream->codecpar, &context), "Could not configure media output");
            return stream;
        }

        void encode(AVCodecContext& context, AVStream& stream, const AVFrame* frame)
        {
            check(avcodec_send_frame(&context, frame), "Could not send a frame to the media encoder");
            for (;;)
            {
                av_packet_unref(packet.get());
                const auto result = avcodec_receive_packet(&context, packet.get());
                if (result == AVERROR(EAGAIN) || result == AVERROR_EOF)
                    return;
                check(result, "Could not encode media packet");
                av_packet_rescale_ts(packet.get(), context.time_base, stream.time_base);
                packet->stream_index = stream.index;
                check(av_interleaved_write_frame(format, packet.get()), "Could not write media packet");
            }
        }
    };

    MediaWriter::MediaWriter(const std::filesystem::path& file, const MediaLayout& layout)
        : m_state(std::make_unique<State>())
    {
        auto& state = *m_state;
        if ((layout.width == 0) != (layout.height == 0) || layout.width > 8192 || layout.height > 8192
            || layout.sample_rate > 384000 || (layout.width == 0 && layout.sample_rate == 0))
            throw std::invalid_argument("Invalid media output layout");
        if (!state.packet)
            throw std::bad_alloc();

        check(avformat_alloc_output_context2(&state.format, nullptr, "matroska", file.string().c_str()),
            "Could not create a Matroska container");
        if (layout.width)
        {
            state.video = state.encoder(AV_CODEC_ID_FFV1);
            state.video->width = layout.width;
            state.video->height = layout.height;
            state.video->pix_fmt = AV_PIX_FMT_BGRA;
            state.video->time_base = {1, 1000};
            state.video_stream = state.output(*state.video);
            state.scaler.reset(sws_getContext(layout.width, layout.height, AV_PIX_FMT_RGBA, layout.width,
                layout.height, state.video->pix_fmt, SWS_POINT, nullptr, nullptr, nullptr));
            if (!state.scaler)
                throw std::runtime_error("Could not configure video export");
        }
        if (layout.sample_rate)
        {
            state.audio = state.encoder(AV_CODEC_ID_PCM_F32LE);
            state.audio->sample_rate = layout.sample_rate;
            state.audio->sample_fmt = AV_SAMPLE_FMT_FLT;
            state.audio->time_base = {1, int32_t(layout.sample_rate)};
            av_channel_layout_default(&state.audio->ch_layout, 2);
            state.audio_stream = state.output(*state.audio);
        }

        check(avio_open(&state.format->pb, file.string().c_str(), AVIO_FLAG_WRITE), "Could not open media output");
        check(avformat_write_header(state.format, nullptr), "Could not write media header");
    }

    MediaWriter::~MediaWriter() = default;

    void MediaWriter::write_video(Timestamp time, std::span<const uint8_t> rgba)
    {
        auto& state = *m_state;
        if (state.finished || !state.video || rgba.size() != size_t(state.video->width) * state.video->height * 4)
            throw std::invalid_argument("Unexpected video frame for this media output");
        const int64_t pts = av_rescale_q(time.count(), microseconds_base, state.video->time_base);
        if (pts <= state.last_video)
            throw std::invalid_argument("Video frame timestamps must increase");

        AvFrame frame(av_frame_alloc());
        if (!frame)
            throw std::bad_alloc();
        frame->format = state.video->pix_fmt;
        frame->width = state.video->width;
        frame->height = state.video->height;
        frame->pts = pts;
        check(av_frame_get_buffer(frame.get(), 0), "Could not allocate a video frame");
        const uint8_t* planes[]{rgba.data()};
        const int strides[]{frame->width * 4};
        check(sws_scale(state.scaler.get(), planes, strides, 0, frame->height, frame->data, frame->linesize),
            "Could not prepare a video frame");
        state.encode(*state.video, *state.video_stream, frame.get());
        state.last_video = pts;
    }

    void MediaWriter::write_audio(Timestamp time, std::span<const float> stereo)
    {
        auto& state = *m_state;
        if (state.finished || !state.audio || stereo.empty() || stereo.size() % 2 != 0
            || stereo.size() / 2 > std::numeric_limits<int32_t>::max())
            throw std::invalid_argument("Unexpected PCM frame for this media output");
        const auto pts = av_rescale_q(time.count(), microseconds_base, state.audio->time_base);
        if (pts < state.next_audio)
            throw std::invalid_argument("Overlapping audio frame timestamps");

        AvFrame frame(av_frame_alloc());
        if (!frame)
            throw std::bad_alloc();
        frame->format = state.audio->sample_fmt;
        frame->sample_rate = state.audio->sample_rate;
        frame->nb_samples = static_cast<int32_t>(stereo.size() / 2);
        frame->pts = pts;
        check(av_channel_layout_copy(&frame->ch_layout, &state.audio->ch_layout), "Could not configure PCM channels");
        check(av_frame_get_buffer(frame.get(), 0), "Could not allocate a PCM frame");
        std::memcpy(frame->data[0], stereo.data(), stereo.size_bytes());
        state.encode(*state.audio, *state.audio_stream, frame.get());
        state.next_audio = pts + frame->nb_samples;
    }

    void MediaWriter::finish()
    {
        auto& state = *m_state;
        if (state.finished)
            return;
        if (state.video)
            state.encode(*state.video, *state.video_stream, nullptr);
        if (state.audio)
            state.encode(*state.audio, *state.audio_stream, nullptr);
        check(av_write_trailer(state.format), "Could not finalize the media container");
        state.finished = true;
        check(avio_closep(&state.format->pb), "Could not close media output");
    }
}
