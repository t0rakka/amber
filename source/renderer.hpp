/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#pragma once

#include <functional>
#include <memory>
#include <iris/widgets.hpp>
#include <mango/vulkan/vulkan.hpp>

namespace amber
{
    // Shared with data/shaders/instruments.frag. Fits the Vulkan 128-byte minimum.
    struct Instruments
    {
        float width, height, x, y;
        float radius, seconds, speed, peak;
        float fraction, travel, activity, mode;
        float graphX, graphY, graphW, graphH;
        uint32_t samples[16];
    };
    static_assert(sizeof(Instruments) == 128);

    class Renderer
    {
    public:
        explicit Renderer(mango::vulkan::VulkanWindow& window);
        ~Renderer();

        void initialize();
        bool beginFrame(const Instruments& instruments);
        using Overlay = std::function<void(iris::Widgets&, VkExtent2D)>;
        void endFrame(int mouse_x, int mouse_y, const Overlay& overlay);
        int width() const;
        int height() const;

    private:
        struct Impl;
        std::unique_ptr<Impl> m_impl;
    };
}
