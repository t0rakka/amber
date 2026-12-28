#include "music.hpp"
#include "../assets.hpp"
#include "../theme.hpp"
#include <mango/core/print.hpp>

namespace amber::audio
{
    void Music::reset()
    {
        track.stop();
        track = {};
        since = 0;
        triggered = ducked = false;
    }

    void Music::update(mango::audio::Device& output, mango::audio::Voice& engine,
                       bool working, double eta, uint64_t elapsed)
    {
        if (!working)
        {
            if (ducked)
                engine.setVolume(1);
            reset();
            return;
        }

        // Latch the cue for this job even when the ETA jumps back up.
        if (triggered)
        {
            if (ducked && (eta <= 10 || !track.active()))
            {
                track.stop(1);
                engine.setVolume(1, 1);
                ducked = false;
            }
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
        for (auto extension : {".ogg", ".mp3", ".wav"})
        {
            const auto path = theme::current.music + extension;
            try
            {
                if (!assets::data().isFile(path))
                    continue;
                track = output.playMusic(assets::data(), path,
                    { .volume = 16000.f / 32768.f, .loop = true, .fadeIn = 2 });
                if (track.active())
                {
                    engine.setVolume(.65f, 2);
                    ducked = true;
                }
                return;
            }
            catch (const std::exception& e)
            {
                mango::printLine(mango::Print::Warning, "Cannot play {}: {}", path, e.what());
            }
        }
    }
}
