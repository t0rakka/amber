#pragma once

#include <cstdint>
#include <mango/audio/audio.hpp>
#include <vector>

namespace amber::audio
{
    enum class Cue : unsigned { Quiet, Ready, Scan, Compress, Extract, Verify, Done, Cancel, Fail, Heavy };

    struct Controls
    {
        Cue cue = Cue::Quiet;
        float speed = 0;
        float load = 0;
    };

    struct EngineSounds
    {
        std::vector<float> idle, pull, high, whine, release, truck, rustle;
    };

    // Single consumer. All time constants and oscillator phases are in audio time.
    class Synth
    {
    public:
        static constexpr int sampleRate = mango::audio::sampleRate;
        // The bank is immutable and must outlive the audio stream.
        const EngineSounds* sounds = nullptr;
        void startScan() { scanHold = sampleRate / 7; }
        void render(std::span<mango::audio::Frame> output, Controls controls) noexcept;

    private:
        Cue cue = Cue::Quiet;
        uint32_t random = 0x5eeda71u;
        float age = 0;
        float gain = 0, rpm = 0, gear = 0, boost = 0, engine = 0, exhaust = 0;
        float crank = 0, turbine = 0, blower = 0, flutter = 0;
        float hiss = 0, rumble = 0, scrape = 0, paper = 0;
        float burst = 0, knock = 0, ping = 0, pitch = 0;
        double idlePos = 0, pullPos = 0, highPos = 0, whinePos = 0;
        double truckPos = 0, rustlePos = 0;
        int scanHold = 0;
        float scanGain = 0;
        bool heavy = false;
        size_t releasePos = 0;
        float releaseGain = 0;
        float noise();
    };
}
