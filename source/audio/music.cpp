#include "music.hpp"
#include "decoder.hpp"
#include "synth.hpp"
#include "../assets.hpp"
#include "../theme.hpp"
#include <mango/core/print.hpp>
#include <algorithm>
#include <chrono>

namespace amber::audio
{
    Music::~Music()
    {
        stop();
    }

    // Called with output closed. Discard buffered samples from the previous theme.
    void Music::reset()
    {
        update(false, 0, 0);
        head = 0;
        tail = 0;
        silent = true;
        fade = 0;
    }

    void Music::stop()
    {
        playing = false;
        if (worker.joinable())
        {
            stopping = true;
            worker.join();
        }
    }

    void Music::update(bool working, double eta, uint64_t elapsed)
    {
        if (!working)
        {
            stop();
            since = 0;
            triggered = false;
            return;
        }

        // Latch the decision so noisy estimates cannot keep restarting the track.
        if (triggered)
        {
            if (eta <= 10)
                playing = false;
            return;
        }
        if (eta <= 40)
        {
            since = 0;
            return;
        }
        if (!since || elapsed < since)
            since = elapsed;
        if (elapsed - since < 3000)
            return;

        triggered = true;
        stopping = false;
        playing = true;
        try
        {
            worker = std::thread([this, base = theme::current.music] { stream(base); });
        }
        catch (const std::exception& e)
        {
            playing = false;
            mango::printLine(mango::Print::Warning, "Music unavailable: {}", e.what());
        }
    }

    void Music::stream(const std::string& base)
    {
        for (auto extension : {".ogg", ".mp3", ".wav"})
        {
            const auto path = base + extension;
            if (stopping || !playing)
                return;
            try
            {
                if (!assets::data().isFile(path))
                    continue;

                while (!stopping && (playing || !silent))
                {
                    Decoder decoder(path.c_str());
                    bool any = false;
                    while (!stopping && (playing || !silent))
                    {
                        const auto write = head.load(std::memory_order_relaxed);
                        const auto free = capacity - (write - tail.load(std::memory_order_acquire));
                        if (free < 2048)
                        {
                            std::this_thread::sleep_for(std::chrono::milliseconds(8));
                            continue;
                        }
                        const auto pos = write % capacity;
                        const auto n = decoder.read(std::span(pcm).subspan(pos, std::min(2048u, capacity - pos)));
                        if (!n)
                            break;
                        head.store(write + uint32_t(n), std::memory_order_release);
                        any = true;
                    }
                    if (!any)
                        break;
                }
            }
            catch (const std::exception& e)
            {
                mango::printLine(mango::Print::Warning, "Cannot play {}: {}", path, e.what());
            }
        }
    }

    void Music::mix(std::span<int16_t> samples, float volume)
    {
        const bool on = playing.load();
        auto read = tail.load(std::memory_order_relaxed);
        const auto end = head.load(std::memory_order_acquire);
        if (stopping || (!on && fade == 0))
        {
            fade = 0;
            silent = true;
            tail.store(end, std::memory_order_release);
            return;
        }
        for (auto& sample : samples)
        {
            if (read == end)
            {
                fade = 0;
                break;
            }
            fade = on ? std::min(1.f, fade + 1.f / (2 * Synth::sampleRate))
                      : std::max(0.f, fade - 1.f / Synth::sampleRate);
            if (!on && fade == 0)
                break;
            const auto music = pcm[read++ % capacity];
            const float mixed = sample * (1.f - .35f * fade) + music * (16000 * volume * fade);
            sample = int16_t(std::clamp(mixed, -32768.f, 32767.f));
        }
        silent = fade == 0;
        tail.store(read, std::memory_order_release);
    }
}
