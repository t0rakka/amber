#include "synth.hpp"
#include <algorithm>
#include <cmath>

namespace amber::audio
{
    namespace
    {
        constexpr float tau = 6.283185307f;
        constexpr float dt = 1.0f / Synth::sampleRate;

        float advance(float& phase, float hz)
        {
            phase += hz * dt;
            if (phase >= 1)
                phase -= 1;
            return phase;
        }

        float loop(const std::vector<float>& clip, double& pos, float rate)
        {
            const size_t i = size_t(pos);
            const size_t next = i+1 == clip.size() ? 0 : i+1;
            const float sample = std::lerp(clip[i], clip[next], float(pos-i));
            pos += rate;
            if (pos >= clip.size())
                pos -= clip.size();
            return sample;
        }

        float blend(float x, float start, float end)
        {
            const float t = std::clamp((x-start)/(end-start), 0.f, 1.f);
            return t*t*(3-2*t);
        }

        float sine(float cycles)
        {
            return std::sin(tau * cycles);
        }
    }

    float Synth::noise()
    {
        random ^= random << 13;
        random ^= random >> 17;
        random ^= random << 5;
        return float(random >> 8) * (2.0f / 16777216.0f) - 1;
    }

    void Synth::render(std::span<mango::audio::Frame> output, Controls controls) noexcept
    {
        const bool drive = controls.cue == Cue::Heavy || controls.cue == Cue::Compress || controls.cue == Cue::Extract;
        const bool scan = controls.cue == Cue::Scan;
        const bool verify = controls.cue == Cue::Verify;
        if (controls.cue != cue)
        {
            if (cue == Cue::Compress || cue == Cue::Extract)
            {
                exhaust = .25f + .75f * boost;
                releaseGain = boost * .95f;
                releasePos = 0;
            }
            if (drive)
                heavy = controls.cue == Cue::Heavy;
            cue = controls.cue;
            age = 0;
            if (drive || (scan && !sounds))
                knock = .65f;
            if (scan)
                burst = 1;
        }
        if (!drive && !scan && !verify && !scanHold && scanGain < .0001f && age > 1.8f)
        {
            std::fill(output.begin(), output.end(), mango::audio::Frame {});
            return;
        }

        const float target = drive ? .13f + .87f * controls.speed : 0;
        const bool turbo = cue == Cue::Extract;
        for (auto& sample : output)
        {
            gain += .003f * (1.f - gain);
            rpm += (target > rpm ? .00019f : .00009f) * (target - rpm);
            boost += .000095f * (rpm - boost);
            engine += (drive ? .001f : .00013f) * (float(drive) - engine);
            const float n = noise();
            rumble += .028f * (n - rumble);
            hiss += .49f * (n - hiss);
            scrape += .16f * (n - scrape);
            float mix = 0;

            const bool indexing = scan || scanHold > 0;
            if (scanHold)
                --scanHold;
            if (sounds && !sounds->rustle.empty())
            {
                scanGain += (indexing ? .004f : .00065f) * (float(indexing) - scanGain);
                if (scanGain > .0001f)
                    mix += .82f * scanGain * loop(sounds->rustle, rustlePos, .94f + .12f*controls.load);
            }
            else
            {
                if (indexing && noise() > 1 - (65 + 165 * controls.load) * dt)
                    burst = .4f + .6f * std::abs(noise());
                paper += .12f * (burst - paper);
                mix += paper * (.45f * (hiss - scrape) + .16f * (n - hiss));
                burst *= .994f;
            }

            // Use recordings when installed. Keep the procedural engine as a fallback.
            gear += .0002f * (float(turbo) - gear);
            if (sounds)
            {
                if (engine > .0001f && heavy && !sounds->truck.empty())
                {
                    const float truck = loop(sounds->truck, truckPos, .64f + .84f*rpm);
                    const float bass = loop(sounds->idle, idlePos, .76f + .52f*rpm);
                    mix += engine * (1.03f*truck + .48f*bass);
                }
                else if (engine > .0001f)
                {
                    const float idle = loop(sounds->idle, idlePos, .82f + rpm);
                    const float pull = loop(sounds->pull, pullPos, .54f + .65f*rpm);
                    const float high = loop(sounds->high, highPos, .42f + .66f*rpm);
                    const float whine = loop(sounds->whine, whinePos, .57f + (.65f + .30f*gear)*boost);
                    const float body = std::lerp(std::lerp(idle, pull, blend(rpm,.23f,.58f)),
                                                 high, blend(rpm,.69f,.90f));
                    const float top = blend(boost,.91f,1.f);
                    mix += engine * ((1.12f+.21f*controls.load)*(1-.88f*top)*body +
                                     (.28f+.50f*top+.12f*gear)*boost*whine);
                }
                if (releaseGain > 0 && releasePos < sounds->release.size())
                {
                    mix += releaseGain * sounds->release[releasePos++];
                    if (drive)
                        releaseGain *= .999f;
                }
            }
            else
            {
                // Firing order, intake noise and two independent geared tones.
                const float rev = advance(crank, 28 + rpm * (turbo ? 130 : 105));
                const float shaft = advance(blower, 195 + 1160 * rpm);
                // Let the turbine coast through a phase change instead of stepping pitch.
                const float impeller = advance(turbine, 320 + boost * (1390 + gear*860));
                const float pulse = sine(4*rev + .07f*sine(rev));
                // The asymmetry of the combustion pulse gives the motor a rasp
                // without a discontinuous sawtooth at high RPM.
                const float firing = std::max(0.f, pulse);
                const float rasp = firing*firing*firing - .2122f;
                const float growl = .16f*sine(rev) + .29f*sine(2*rev) + .13f*pulse +
                                    .11f*sine(6*rev) + .065f*sine(8*rev) + .22f*rasp;
                // Fade the cylinders out over the last few percent of turbine RPM.
                const float top = std::clamp((boost - .93f) / .07f, 0.f, 1.f);
                const float whine = top * top * (3 - 2*top);
                mix += engine * (1 - whine) * ((.53f + .21f*controls.load)*growl + (.35f + .25f*pulse)*rumble);
                mix += engine * rpm * (1 - .7f*whine) * (.075f*sine(shaft) + .03f*sine(2*shaft));
                const float valve = .5f + .5f*sine(advance(flutter, 7 + 16*boost));
                mix += (engine*boost + exhaust*valve) *
                    ((.06f + .045f*gear + .075f*whine)*sine(impeller + .04f*sine(shaft)) + .13f*(hiss-rumble));
                mix += exhaust * valve * .48f * (scrape - rumble);
            }
            exhaust *= .99989f;

            // Short cues are sample timed, so one frame of work can still produce a finish sound.
            float tone = 0, hz = 0;
            if (verify)
            {
                const float sweep = advance(ping, 2 + controls.speed*4);
                tone = .073f * std::exp(-sweep*8);
                hz = 740 + sweep*420;
            }
            else if (cue == Cue::Ready || cue == Cue::Done)
            {
                const bool finish = cue == Cue::Done;
                const float start = finish ? .32f : 0.f;
                const float t = age - start;
                if (t >= 0)
                {
                    if (t < dt)
                        knock = .85f;
                    const float second = finish && t >= .084f ? .084f : 0.f;
                    hz = second ? 1108.73f : 739.99f;
                    tone = .105f * std::exp(-14*(t-second));
                }
            }
            else if (cue == Cue::Fail || cue == Cue::Cancel)
            {
                const bool fail = cue == Cue::Fail;
                hz = (fail ? 235.f : 435.f) * std::exp(-age*3);
                tone = .18f * std::exp(-age*7);
                if (fail && (age < dt || (age >= .16f && age < .16f+dt)))
                    knock = 1;
            }
            mix += tone * sine(advance(pitch,hz));
            mix += knock * (.36f*n + .42f*sine(122*age));
            knock *= .996f;
            if (age < 2)
                age += dt;
            const float mono = (30000.f / 32768.f) * std::clamp(mix*gain,-1.f,1.f);
            sample = {mono, mono};
        }
    }
}
