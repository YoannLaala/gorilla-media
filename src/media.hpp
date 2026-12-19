#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <variant>
#include <vector>

namespace Gorilla::Media
{
    using Timestamp = std::chrono::microseconds;

    struct VideoFrame
    {
        Timestamp time;
        uint32_t width;
        uint32_t height;
        std::vector<uint8_t> rgba;
    };

    struct AudioFrame
    {
        Timestamp time;
        uint32_t sample_rate;
        std::vector<float> stereo;
    };

    using Frame = std::variant<VideoFrame, AudioFrame>;

    class MediaReader
    {
    public:
        explicit MediaReader(const std::filesystem::path& file, uint32_t sample_rate = 48000);
        ~MediaReader();
        MediaReader(const MediaReader&) = delete;
        MediaReader& operator=(const MediaReader&) = delete;

        bool has_audio() const;
        bool has_video() const;
        std::optional<Frame> read();
        void seek(Timestamp time);

    private:
        struct State;
        std::unique_ptr<State> m_state;
    };

    struct MediaLayout
    {
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t sample_rate = 0;
    };

    class MediaWriter
    {
    public:
        MediaWriter(const std::filesystem::path& file, const MediaLayout& layout);
        ~MediaWriter();
        MediaWriter(const MediaWriter&) = delete;
        MediaWriter& operator=(const MediaWriter&) = delete;

        void write_video(Timestamp time, std::span<const uint8_t> rgba);
        void write_audio(Timestamp time, std::span<const float> stereo);
        void finish();

    private:
        struct State;
        std::unique_ptr<State> m_state;
    };
}
