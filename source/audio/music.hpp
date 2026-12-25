#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <span>
#include <thread>
#include <string>

namespace amber::audio
{
    class Music
    {
    public:
        ~Music();
        void reset();
        void update(bool working, double eta, uint64_t elapsed);
        void mix(std::span<int16_t> samples, float volume);

    private:
        void stream(const std::string& base);
        void stop();
        uint64_t since = 0;
        bool triggered = false;
        // One producer, one audio callback. Only publish complete blocks.
        static constexpr uint32_t capacity = 32768;
        std::array<float, capacity> pcm;
        std::atomic<uint32_t> head {0}, tail {0};
        std::atomic<bool> silent {true};
        std::atomic<bool> playing {false}, stopping {false};
        float fade = 0; // audio thread only
        std::thread worker;
    };
}
