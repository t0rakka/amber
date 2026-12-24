#include "sound.hpp"
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <mango/core/endian.hpp>
#include <mango/core/print.hpp>
#include <mango/filesystem/file.hpp>
#include "../assets.hpp"

namespace amber::audio
{
    static_assert(std::atomic<uint32_t>::is_always_lock_free);

    namespace
    {
        // Amber assets use a canonical PCM WAV header, mono signed 16-bit at 48 kHz.
        std::vector<float> loadClip(const char* name)
        {
            mango::filesystem::File file(assets::data(), name);
            const auto* p = file.data();
            if (file.size() < 48 || std::memcmp(p, "RIFF", 4) ||
                std::memcmp(p + 8, "WAVEfmt ", 8) || mango::littleEndian::uload32(p+16) != 16 ||
                mango::littleEndian::uload16(p+20) != 1 || mango::littleEndian::uload16(p+22) != 1 ||
                mango::littleEndian::uload32(p+24) != Synth::sampleRate ||
                mango::littleEndian::uload16(p+34) != 16 || std::memcmp(p+36, "data", 4) ||
                mango::littleEndian::uload32(p+40) != file.size()-44 || (file.size() & 1))
                throw std::runtime_error(std::string("Invalid Amber audio clip ") + name);

            std::vector<float> clip((file.size()-44)/2);
            for (size_t i = 0; i < clip.size(); ++i)
                clip[i] = int16_t(mango::littleEndian::uload16(p+44+2*i)) / 32768.f;
            return clip;
        }
    }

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
    }

    void Sound::toggle(bool confirm)
    {
        if (active)
        {
            output.close();
            active = false;
            return;
        }

        scanPending = false;
        synth = {};
        if (bank.idle.empty())
        {
            try
            {
                bank = {loadClip("audio/engine-idle-loop.wav"),
                        loadClip("audio/v8-supercharged-pull-loop.wav"),
                        loadClip("audio/v8-high-revs-loop.wav"),
                        loadClip("audio/v8-upper-whine-loop.wav"),
                        loadClip("audio/turbo-spool-and-release.wav"),
                        loadClip("audio/truck-engine-heavy-loop.wav"),
                        loadClip("audio/indexing-rapina-loop.wav")};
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

    void Sound::update(Cue cue, float speed, float load)
    {
        if (!active)
            return;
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
