#pragma once

#include <cstdint>
#include <span>

namespace amber::audio
{
    enum class Cue : unsigned { Quiet, Ready, Scan, Compress, Extract, Verify, Done, Cancel, Fail };

    struct Controls
    {
        Cue cue = Cue::Quiet;
        float speed = 0;
        float load = 0;
        float volume = 0;
    };

    // Single consumer. All time constants and oscillator phases are in audio time.
    class Synth
    {
    public:
        static constexpr int sampleRate = 48000;
        void render(std::span<int16_t> output, Controls controls);

    private:
        Cue cue = Cue::Quiet;
        uint32_t random = 0x5eeda71u;
        float age = 0;
        float gain = 0, rpm = 0, gear = 0, boost = 0, engine = 0, exhaust = 0;
        float crank = 0, turbine = 0, blower = 0, flutter = 0;
        float hiss = 0, rumble = 0, scrape = 0, paper = 0;
        float burst = 0, knock = 0, ping = 0, pitch = 0;
        float noise();
    };
}
