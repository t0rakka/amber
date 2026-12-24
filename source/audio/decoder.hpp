#pragma once

#include <memory>
#include <span>
#include <string>
#include <vector>

namespace amber::audio
{
    // One pass over a mapped asset, converted to the mixer's mono sample rate.
    class Decoder
    {
    public:
        explicit Decoder(const std::string& path);
        ~Decoder();
        size_t read(std::span<float> output);

    private:
        struct State;
        std::unique_ptr<State> state;
    };

    std::vector<float> loadClip(const char* path);
}
