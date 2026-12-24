#include "decoder.hpp"
#include "synth.hpp"
#include "../assets.hpp"
#include <mango/filesystem/file.hpp>
#include <algorithm>
#include <cmath>
#include <climits>
#include <cstring>
#include <stdexcept>

#define DR_MP3_NO_STDIO
#define DR_MP3_IMPLEMENTATION
#include "../../external/dr_mp3.h"
#define DR_WAV_NO_STDIO
#define DR_WAV_IMPLEMENTATION
#include "../../external/dr_wav.h"
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include "../../external/stb_vorbis.c"

namespace amber::audio
{
    struct Decoder::State
    {
        mango::filesystem::File file;
        drwav wav {};
        drmp3 mp3 {};
        stb_vorbis* ogg = nullptr;
        bool wave = false, mpeg = false;
        unsigned channels = 0, rate = 0;
        float pcm[4096];
        int offset = 0, frames = 0;
        float a = 0, b = 0;
        double phase = 0;
        bool ready = false, last = false, ended = false;

        explicit State(const std::string& path) : file(assets::data(), path) {}

        ~State()
        {
            if (ogg) stb_vorbis_close(ogg);
            if (wave) drwav_uninit(&wav);
            if (mpeg) drmp3_uninit(&mp3);
        }

        bool open()
        {
            const auto* data = file.data();
            const auto size = file.size();
            if (size < 4 || size > SIZE_MAX)
                return false;
            if (!std::memcmp(data, "OggS", 4))
            {
                if (size > INT_MAX)
                    return false;
                ogg = stb_vorbis_open_memory(data, int(size), nullptr, nullptr);
                if (!ogg)
                    return false;
                const auto info = stb_vorbis_get_info(ogg);
                channels = info.channels;
                rate = info.sample_rate;
            }
            else if ((wave = drwav_init_memory(&wav, data, size_t(size), nullptr) != 0))
            {
                channels = wav.channels;
                rate = wav.sampleRate;
            }
            else if ((mpeg = drmp3_init_memory(&mp3, data, size_t(size), nullptr) != 0))
            {
                channels = mp3.channels;
                rate = mp3.sampleRate;
            }
            return channels && channels <= 8 && rate >= 1000 && rate <= 384000;
        }

        bool next(float& value)
        {
            if (offset >= frames)
            {
                const int count = int(std::size(pcm) / channels);
                if (ogg)
                    frames = stb_vorbis_get_samples_float_interleaved(ogg, channels, pcm, int(std::size(pcm)));
                else if (wave)
                    frames = int(drwav_read_pcm_frames_f32(&wav, count, pcm));
                else
                    frames = int(drmp3_read_pcm_frames_f32(&mp3, count, pcm));
                offset = 0;
                if (frames <= 0)
                    return false;
            }
            const auto* p = pcm + offset++ * channels;
            float sum = 0;
            for (unsigned i = 0; i < channels; ++i)
                sum += p[i];
            value = std::isfinite(sum) ? std::clamp(sum / channels, -1.f, 1.f) : 0.f;
            return true;
        }
    };

    Decoder::Decoder(const std::string& path) : state(std::make_unique<State>(path))
    {
        if (!state->open())
            throw std::runtime_error("Invalid or unsupported audio: " + path);
    }

    Decoder::~Decoder() = default;

    size_t Decoder::read(std::span<float> output)
    {
        auto& s = *state;
        if (!s.ready)
        {
            if (!s.next(s.a))
                return 0;
            s.last = !s.next(s.b);
            s.ready = true;
        }
        size_t n = 0;
        while (n < output.size() && !s.ended)
        {
            output[n++] = s.last ? s.a : std::lerp(s.a, s.b, float(s.phase / Synth::sampleRate));
            s.phase += s.rate;
            while (s.phase >= Synth::sampleRate)
            {
                s.phase -= Synth::sampleRate;
                if (s.last)
                {
                    s.ended = true;
                    break;
                }
                s.a = s.b;
                s.last = !s.next(s.b);
            }
        }
        return n;
    }

    std::vector<float> loadClip(const char* path)
    {
        Decoder decoder(path);
        std::vector<float> samples;
        float block[4096];
        while (const size_t n = decoder.read(block))
            samples.insert(samples.end(), block, block + n);
        if (samples.size() < 2)
            throw std::runtime_error(std::string("Empty audio clip: ") + path);
        return samples;
    }
}
