#pragma once

#include <mango/audio/audio.hpp>
#include <cstdint>

namespace amber::audio
{
    class Music
    {
        mango::audio::Voice track;
        uint64_t since = 0;
        bool triggered = false;
        bool ducked = false;

    public:
        void reset();
        void update(mango::audio::Device& output, mango::audio::Voice& engine,
                    bool working, double eta, uint64_t elapsed);
    };
}
