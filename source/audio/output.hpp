#pragma once

#include <cstdint>
#include <memory>
#include <span>

namespace amber::audio
{
    // One mono signed PCM stream. The caller owns context until close returns.
    class Output
    {
    public:
        using Render = void (*)(void* context, std::span<int16_t> samples);
        Output();
        ~Output();
        bool open(int sampleRate, Render render, void* context);
        void close();

    private:
        struct Device;
        std::unique_ptr<Device> device;
    };
}
