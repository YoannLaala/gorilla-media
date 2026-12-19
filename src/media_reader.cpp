#include "media.hpp"
#include "ffmpeg.hpp"

#include <limits>

namespace Gorilla::Media
{
    struct MediaReader::State
    {
        std::unique_ptr<AVFormatContext, Delete<AVFormatContext, avformat_close_input>> format;
        Codec video;
        Codec audio;
        int32_t video_index = -1;
        int32_t audio_index = -1;
        int32_t active = -1;
        bool end_of_input = false;
        bool video_flushed = false;
        bool audio_flushed = false;
        Packet packet{av_packet_alloc()};
        AvFrame frame{av_frame_alloc()};
        Scaler scaler{nullptr, &sws_freeContext};
        Resampler resampler;
        Timestamp audio_end{};
        uint32_t sample_rate;

        explicit State(const std::filesystem::path& path, uint32_t rate)
            : sample_rate(rate)
        {
            if (rate == 0 || rate > 384000 || !packet || !frame)
                throw std::invalid_argument("Invalid media sample rate or FFmpeg allocation failed");

            AVFormatContext* input = nullptr;
            AVDictionary* options = nullptr;
            av_dict_set(&options, "protocol_whitelist", "file", 0);
            const auto opened = avformat_open_input(&input, path.string().c_str(), nullptr, &options);
            av_dict_free(&options);
            format.reset(input);
            check(opened, "Could not open media");
            check(avformat_find_stream_info(format.get(), nullptr), "Could not read media streams");
            video = open_decoder(AVMEDIA_TYPE_VIDEO, video_index);
            audio = open_decoder(AVMEDIA_TYPE_AUDIO, audio_index);
            if (!audio && !video)
                throw std::runtime_error("Media contains no supported audio or video streams");
        }

        Codec open_decoder(AVMediaType type, int32_t& index)
        {
            const AVCodec* codec = nullptr;
            const int32_t stream = av_find_best_stream(format.get(), type, -1, -1, &codec, 0);
            if (stream == AVERROR_STREAM_NOT_FOUND)
                return {};
            check(stream, "Could not find a media decoder");
            Codec context(avcodec_alloc_context3(codec));
            if (!context)
                throw std::bad_alloc();
            check(avcodec_parameters_to_context(context.get(), format->streams[stream]->codecpar),
                "Could not configure a media decoder");
            context->thread_count = 2;
            check(avcodec_open2(context.get(), codec, nullptr), "Could not open a media decoder");
            index = stream;
            return context;
        }

        AVCodecContext* decoder(int32_t index)
        {
            if (index >= 0 && index == video_index)
                return video.get();
            if (index >= 0 && index == audio_index)
                return audio.get();
            return nullptr;
        }

        Timestamp timestamp() const
        {
            if (frame->best_effort_timestamp == AV_NOPTS_VALUE)
                return {};
            const auto* stream = format->streams[active];
            return Timestamp(av_rescale_q(frame->best_effort_timestamp, stream->time_base, microseconds_base));
        }

        VideoFrame video_frame()
        {
            const auto width = frame->width;
            const auto height = frame->height;
            if (width <= 0 || height <= 0 || width > 8192 || height > 8192)
                throw std::runtime_error("Invalid or unsupported video dimensions");

            scaler.reset(sws_getCachedContext(scaler.release(), width, height, AVPixelFormat(frame->format),
                width, height, AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr, nullptr));
            if (!scaler)
                throw std::runtime_error("Could not configure video conversion");
            VideoFrame result{timestamp(), uint32_t(width), uint32_t(height),
                std::vector<uint8_t>(size_t(width) * height * 4)};
            uint8_t* planes[]{result.rgba.data()};
            int strides[]{width * 4};
            check(sws_scale(scaler.get(), frame->data, frame->linesize, 0, height, planes, strides),
                "Could not convert the video frame");
            return result;
        }

        AudioFrame audio_frame()
        {
            if (frame->sample_rate <= 0 || frame->nb_samples < 0)
                throw std::runtime_error("Invalid decoded audio frame");
            if (!resampler)
            {
                AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
                SwrContext* input = nullptr;
                const auto configured = swr_alloc_set_opts2(&input, &stereo, AV_SAMPLE_FMT_FLT, sample_rate,
                    &frame->ch_layout, AVSampleFormat(frame->format), frame->sample_rate, 0, nullptr);
                resampler.reset(input);
                check(configured, "Could not configure PCM conversion");
                check(swr_init(resampler.get()), "Could not start PCM conversion");
            }

            const auto delay = swr_get_delay(resampler.get(), frame->sample_rate);
            const auto time = timestamp() - Timestamp(av_rescale(delay, AV_TIME_BASE, frame->sample_rate));
            return convert_audio(time, const_cast<const uint8_t**>(frame->extended_data), frame->nb_samples);
        }

        AudioFrame convert_audio(Timestamp time, const uint8_t** input, int32_t count)
        {
            const int32_t capacity = swr_get_out_samples(resampler.get(), count);
            check(capacity, "Could not size the PCM frame");
            AudioFrame result{time, sample_rate, std::vector<float>(size_t(capacity) * 2)};
            auto* data = reinterpret_cast<uint8_t*>(result.stereo.data());
            const int32_t samples = swr_convert(resampler.get(), &data, capacity, input, count);
            check(samples, "Could not convert PCM");
            result.stereo.resize(size_t(samples) * 2);
            if (samples)
                audio_end = time + Timestamp(av_rescale(samples, AV_TIME_BASE, sample_rate));
            return result;
        }
    };

    MediaReader::MediaReader(const std::filesystem::path& file, uint32_t rate)
        : m_state(std::make_unique<State>(file, rate))
    {
    }

    MediaReader::~MediaReader() = default;
    bool MediaReader::has_audio() const { return bool(m_state->audio); }
    bool MediaReader::has_video() const { return bool(m_state->video); }

    std::optional<Frame> MediaReader::read()
    {
        auto& state = *m_state;
        for (;;)
        {
            if (auto* active = state.decoder(state.active))
            {
                av_frame_unref(state.frame.get());
                const auto received = avcodec_receive_frame(active, state.frame.get());
                if (received == 0)
                {
                    if (state.active == state.video_index)
                        return state.video_frame();
                    auto audio = state.audio_frame();
                    if (!audio.stereo.empty())
                        return audio;
                    continue;
                }
                if (received != AVERROR(EAGAIN) && received != AVERROR_EOF)
                    check(received, "Could not decode media");
                state.active = -1;
            }

            if (state.end_of_input)
            {
                if (state.video && !state.video_flushed)
                {
                    check(avcodec_send_packet(state.video.get(), nullptr), "Could not drain video");
                    state.video_flushed = true;
                    state.active = state.video_index;
                    continue;
                }
                if (state.audio && !state.audio_flushed)
                {
                    check(avcodec_send_packet(state.audio.get(), nullptr), "Could not drain audio");
                    state.audio_flushed = true;
                    state.active = state.audio_index;
                    continue;
                }
                if (state.resampler)
                {
                    auto tail = state.convert_audio(state.audio_end, nullptr, 0);
                    if (!tail.stereo.empty())
                        return tail;
                    state.resampler.reset();
                }
                return std::nullopt;
            }

            av_packet_unref(state.packet.get());
            const auto read = av_read_frame(state.format.get(), state.packet.get());
            if (read == AVERROR_EOF)
            {
                state.end_of_input = true;
                continue;
            }
            check(read, "Could not read a media packet");
            if (auto* context = state.decoder(state.packet->stream_index))
            {
                check(avcodec_send_packet(context, state.packet.get()), "Could not submit a media packet");
                state.active = state.packet->stream_index;
            }
        }
    }

    void MediaReader::seek(Timestamp time)
    {
        auto& state = *m_state;
        check(av_seek_frame(state.format.get(), -1, time.count(), AVSEEK_FLAG_BACKWARD), "Could not seek media");
        if (state.video)
            avcodec_flush_buffers(state.video.get());
        if (state.audio)
            avcodec_flush_buffers(state.audio.get());
        state.resampler.reset();
        state.active = -1;
        state.end_of_input = false;
        state.video_flushed = false;
        state.audio_flushed = false;
    }
}
