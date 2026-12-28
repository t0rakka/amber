#include "sound.hpp"
#include <algorithm>
#include "../assets.hpp"
#include <stdexcept>
#include "../theme.hpp"
#include <mango/core/print.hpp>

namespace amber::audio
{
    static_assert(std::atomic<uint32_t>::is_always_lock_free);

    static std::vector<float> loadClip(const std::string& path)
    {
        mango::audio::Sample sample(assets::data(), path);
        if (sample.frames().size() < 2)
            throw std::runtime_error("Empty audio clip: " + path);

        std::vector<float> clip;
        clip.reserve(sample.frames().size());
        for (auto frame : sample.frames())
            clip.push_back(.5f * (frame.left + frame.right));
        return clip;
    }

    void Sound::publish()
    {
        auto byte = [](float v) { return uint32_t(std::clamp(v,0.f,1.f)*255 + .5f); };
        controls.store(uint32_t(latest.cue) | (byte(latest.speed)<<8) |
                       (byte(latest.load)<<16), std::memory_order_relaxed);
    }

    void Sound::generate(void* user, std::span<mango::audio::Frame> samples) noexcept
    {
        auto& self = *static_cast<Sound*>(user);
        const uint32_t word = self.controls.load(std::memory_order_relaxed);
        auto value = [word](int shift) { return float((word>>shift)&255)/255; };
        if (self.scanPending.exchange(false, std::memory_order_relaxed))
            self.synth.startScan();
        self.synth.render(samples,{Cue(word&255),value(8),value(16)});
    }

    void Sound::reload()
    {
        const bool resume = requested;
        if (active)
            toggle(false);
        bank = {};
        music.reset();
        failed = false;
        requested = false;
        if (resume)
            toggle(false);
    }

    void Sound::toggle(bool confirm)
    {
        requested = !active;
        const auto& style = theme::current;
        if (!active && style.profile == "silent")
        {
            failed = true;
            return;
        }
        if (active)
        {
            music.reset();
            output.close();
            active = false;
            return;
        }

        scanPending = false;
        synth = {};
        if (bank.idle.empty() && !style.idleLoop.empty())
        {
            try
            {
                bank = {loadClip(style.idleLoop),
                        loadClip(style.pullLoop),
                        loadClip(style.highLoop),
                        loadClip(style.whineLoop),
                        loadClip(style.release),
                        loadClip(style.heavyLoop),
                        loadClip(style.scanLoop)};
            }
            catch (const std::exception& e)
            {
                mango::printLine(mango::Print::Warning, "Using synthesized engine sounds: {}", e.what());
            }
        }
        if (!bank.idle.empty())
            synth.sounds = &bank;
        latest = {confirm ? Cue::Ready : Cue::Quiet};
        publish();
        output.setVolume(level);
        engine = output.play(generate, this);
        active = engine.active() && output.open();
        if (!active)
            output.close();
        failed = !active;
    }

    void Sound::setVolume(float value)
    {
        level = std::clamp(value,0.f,1.f);
        output.setVolume(level);
    }

    void Sound::update(Cue cue, float speed, float load, double eta, uint64_t elapsed)
    {
        if (!active)
            return;
        const bool working = cue == Cue::Compress || cue == Cue::Heavy ||
                             cue == Cue::Extract || cue == Cue::Verify;
        output.collect();
        music.update(output, engine, working, eta, elapsed);
        // Allow a short confirmation or end cue to ring out across screen changes.
        if (cue == Cue::Quiet && (latest.cue == Cue::Ready || latest.cue == Cue::Done ||
            latest.cue == Cue::Fail || latest.cue == Cue::Cancel))
            return;
        if (cue == Cue::Scan && latest.cue != Cue::Scan)
            scanPending.store(true, std::memory_order_relaxed);
        latest = {cue, speed, load};
        publish();
    }
}
