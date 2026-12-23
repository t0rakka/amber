#include "sound.hpp"
#include <algorithm>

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
        self.synth.render(samples,{Cue(word&255),value(8),value(16),value(24)});
    }

    void Sound::toggle()
    {
        if (active)
        {
            output.close();
            active = false;
            return;
        }

        synth = {};
        latest = {Cue::Ready};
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

    void Sound::update(Cue cue, float speed, float load)
    {
        if (!active)
            return;
        // Allow a short confirmation or end cue to ring out across screen changes.
        if (cue == Cue::Quiet && (latest.cue == Cue::Ready || latest.cue == Cue::Done ||
            latest.cue == Cue::Fail || latest.cue == Cue::Cancel))
            return;
        latest = {cue, speed, load};
        publish();
    }
}
