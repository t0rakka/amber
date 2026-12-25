#include "sound.hpp"
#include <algorithm>
#include "decoder.hpp"
#include "../theme.hpp"
#include <mango/core/print.hpp>

namespace amber::audio
{
    static_assert(std::atomic<uint32_t>::is_always_lock_free);

    void Sound::publish()
    {
        auto byte = [](float v) { return uint32_t(std::clamp(v,0.f,1.f)*255 + .5f); };
        controls.store(uint32_t(latest.cue) | (byte(latest.speed)<<8) |
                       (byte(latest.load)<<16) | (byte(level)<<24), std::memory_order_relaxed);
    }

    void Sound::generate(void* user, std::span<int16_t> samples)
    {
        auto& self = *static_cast<Sound*>(user);
        const uint32_t word = self.controls.load(std::memory_order_relaxed);
        auto value = [word](int shift) { return float((word>>shift)&255)/255; };
        if (self.scanPending.exchange(false, std::memory_order_relaxed))
            self.synth.startScan();
        self.synth.render(samples,{Cue(word&255),value(8),value(16),value(24)});
        self.music.mix(samples, value(24));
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
            music.update(false, 0, 0);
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
                bank = {loadClip(style.idleLoop.c_str()),
                        loadClip(style.pullLoop.c_str()),
                        loadClip(style.highLoop.c_str()),
                        loadClip(style.whineLoop.c_str()),
                        loadClip(style.release.c_str()),
                        loadClip(style.heavyLoop.c_str()),
                        loadClip(style.scanLoop.c_str())};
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
        active = output.open(Synth::sampleRate, generate, this);
        failed = !active;
    }

    void Sound::setVolume(float value)
    {
        level = std::clamp(value,0.f,1.f);
        if (active)
            publish();
    }

    void Sound::update(Cue cue, float speed, float load, double eta, uint64_t elapsed)
    {
        if (!active)
            return;
        const bool working = cue == Cue::Compress || cue == Cue::Heavy ||
                             cue == Cue::Extract || cue == Cue::Verify;
        music.update(working, eta, elapsed);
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
