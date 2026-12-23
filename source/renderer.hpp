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
    class Renderer
    {
    public:
        explicit Renderer(mango::vulkan::VulkanWindow& window);
        ~Renderer();

        void initialize();
        bool beginFrame();
        using Overlay = std::function<void(iris::Widgets&, VkExtent2D)>;
        void endFrame(int mouse_x, int mouse_y, const Overlay& overlay);
        int width() const;
        int height() const;

    private:
        struct Impl;
        std::unique_ptr<Impl> m_impl;
    };
}
