/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#pragma once

#include <array>
#include <iris/canvas.hpp>
#include <mango/vulkan/allocator.hpp>

namespace amber
{
    class ReadoutGlow : private mango::NonCopyable
    {
        VkDevice device {};
        mango::vulkan::Allocator* allocator {};
        VkPipeline pipeline {};
        VkPipelineLayout layout {};
        VkDescriptorSetLayout bindings {};
        VkDescriptorPool pool {};
        VkDescriptorSet set {};
        VkImageView target {};
        VkExtent2D size {};
        VkDeviceSize scratchWords = 0;
        mango::vulkan::BufferAllocation scratch {};

    public:
        std::array<float, 482> curve {};
        iris::Rect area {}, plot {};
        float pixels = 0, plotPixels = 0;
        ~ReadoutGlow();
        void initialize(VkDevice vk, mango::vulkan::Allocator& memory);
        void apply(VkCommandBuffer cmd, VkImageView view, VkExtent2D extent);
    };
}
