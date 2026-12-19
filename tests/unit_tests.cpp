#include "media.hpp"

#include <iostream>

namespace
{
    bool test_resample(const std::filesystem::path& file)
    {
        using namespace Gorilla::Media;
        using namespace std::chrono_literals;

        MediaWriter writer(file, {0, 0, 44100});
        const std::vector<float> pcm(4410 * 2, 0.25f);
        writer.write_audio(0ms, pcm);
        writer.finish();

        MediaReader reader(file, 48000);
        size_t frames = 0;
        while (auto frame = reader.read())
        {
            const auto* audio = std::get_if<AudioFrame>(&*frame);
            const auto expected = Timestamp(frames * 1000000 / 48000);
            if (!audio || audio->sample_rate != 48000 || std::chrono::abs(audio->time - expected) > 1us)
                return false;
            frames += audio->stereo.size() / 2;
        }
        return frames == 4800;
    }
}

int main(int argc, char** argv)
{
    using namespace Gorilla::Media;
    using namespace std::chrono_literals;

    if (argc != 3)
        return 1;

    try
    {
        const std::filesystem::path file = argv[2];
        const std::string_view name = argv[1];
        if (name == "resample")
            return test_resample(file) ? 0 : 1;
        if (name != "roundtrip")
            return 1;

        MediaWriter writer(file, {32, 24, 48000});
        std::vector<uint8_t> pixels(32 * 24 * 4);
        for (size_t i = 0; i < pixels.size(); i += 4)
        {
            pixels[i] = uint8_t(i);
            pixels[i + 1] = 48;
            pixels[i + 2] = 193;
            pixels[i + 3] = 255;
        }

        const std::vector<float> pcm(960 * 2, 0.25f);
        for (int i = 0; i < 3; ++i)
        {
            writer.write_video(i * 20ms, pixels);
            writer.write_audio(i * 20ms, pcm);
        }
        writer.finish();

        MediaReader reader(file);
        if (!reader.has_audio() || !reader.has_video())
            return 1;

        int video = 0;
        int audio = 0;
        while (auto frame = reader.read())
        {
            if (const auto* image = std::get_if<VideoFrame>(&*frame))
            {
                if (image->time != video++ * 20ms || image->rgba != pixels)
                    return 1;
            }
            else if (const auto* sound = std::get_if<AudioFrame>(&*frame))
            {
                if (sound->time != audio++ * 20ms || sound->stereo != pcm)
                    return 1;
            }
        }
        if (video != 3 || audio != 3)
            return 1;

        reader.seek(0ms);
        const auto first = reader.read();
        return first && std::visit([](const auto& frame) { return frame.time == 0ms; }, *first) ? 0 : 1;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
