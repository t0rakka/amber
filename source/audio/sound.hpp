#pragma once

#include "output.hpp"
#include "music.hpp"
#include "synth.hpp"
#include <atomic>

namespace amber::audio
{
    class Sound
    {
    public:
        bool enabled() const { return active; }
        bool unavailable() const { return failed; }
        float volume() const { return level; }
        void setVolume(float value);
        void reload();
        void toggle(bool confirm = true);
        void update(Cue cue, float speed, float load, double eta = 0, uint64_t elapsed = 0);

    private:
        bool requested = false;
        bool active = false;
        bool failed = false;
        float level = .35f;
        Controls latest {};
        void publish();
        static void generate(void* user, std::span<int16_t> samples);

        // Only the audio consumer touches synth while output is open.
        std::atomic<uint32_t> controls {0};
        // A directory may finish scanning before the next audio callback.
        std::atomic<bool> scanPending {false};
        EngineSounds bank;
        Synth synth;
        Music music;
        Output output; // stop callbacks before destroying their state
    };
}
