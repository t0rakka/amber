/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#include "readout_glow.hpp"
#include <algorithm>
#include <cmath>
#include "assets.hpp"
#include "theme.hpp"
#include <mango/filesystem/file.hpp>
#include <mango/vulkan/compiler.hpp>
#include <mango/core/exception.hpp>

namespace amber
{
    using namespace mango::vulkan;

    namespace
    {
        struct Params
        {
            int x, y, width, height, vertical;
            float pixels;
            int trace;
            int margin;
            iris::Color core, inner, outer;
        };

        static_assert(offsetof(Params, core) == 32 && sizeof(Params) == 80);

        void check(VkResult result)
        {
            if (result != VK_SUCCESS)
                MANGO_EXCEPTION("Readout glow failed ({})", int(result));
        }
    }

    ReadoutGlow::~ReadoutGlow()
    {
        if (!device)
            return;
        vkDestroyPipeline(device, pipeline, nullptr);
        vkDestroyPipelineLayout(device, layout, nullptr);
        vkDestroyDescriptorPool(device, pool, nullptr);
        vkDestroyDescriptorSetLayout(device, bindings, nullptr);
        if (scratch)
            allocator->destroyBuffer(scratch);
    }

    void ReadoutGlow::initialize(VkDevice vk, Allocator& memory)
    {
        device = vk;
        allocator = &memory;
        VkDescriptorSetLayoutBinding entries[] = {
            {0, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT},
            {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT},
        };
        VkDescriptorSetLayoutCreateInfo info {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        info.bindingCount = 2;
        info.pBindings = entries;
        check(vkCreateDescriptorSetLayout(device, &info, nullptr, &bindings));
        VkDescriptorPoolSize sizes[] = {{entries[0].descriptorType, 1}, {entries[1].descriptorType, 1}};
        VkDescriptorPoolCreateInfo poolInfo {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        poolInfo.maxSets = 1;
        poolInfo.poolSizeCount = 2;
        poolInfo.pPoolSizes = sizes;
        check(vkCreateDescriptorPool(device, &poolInfo, nullptr, &pool));
        VkDescriptorSetAllocateInfo alloc {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorPool = pool;
        alloc.descriptorSetCount = 1;
        alloc.pSetLayouts = &bindings;
        check(vkAllocateDescriptorSets(device, &alloc, &set));

        VkPushConstantRange range {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Params)};
        VkPipelineLayoutCreateInfo pipelineInfo {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pipelineInfo.setLayoutCount = 1;
        pipelineInfo.pSetLayouts = &bindings;
        pipelineInfo.pushConstantRangeCount = 1;
        pipelineInfo.pPushConstantRanges = &range;
        check(vkCreatePipelineLayout(device, &pipelineInfo, nullptr, &layout));

        mango::filesystem::File file(assets::data(), "shaders/readout.comp");
        Compiler compiler;
        auto code = compiler.compile(std::string_view(reinterpret_cast<const char*>(file.data()), file.size()),
                                     ShaderStage::Compute);
        if (!code)
            MANGO_EXCEPTION("Readout glow: {}", code.log);
        VkComputePipelineCreateInfo compute {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        compute.layout = layout;
        compute.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,
            VK_SHADER_STAGE_COMPUTE_BIT, Compiler::createShaderModule(device, code), "main"};
        auto result = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &compute, nullptr, &pipeline);
        vkDestroyShaderModule(device, compute.stage.module, nullptr);
        check(result);
    }

    void ReadoutGlow::apply(VkCommandBuffer cmd, VkImageView view, VkExtent2D extent)
    {
        if (extent.width != size.width || extent.height != size.height)
            target = VK_NULL_HANDLE;
        if (!pipeline || (!pixels && !plotPixels))
            return;
        // Both graph layouts fit within half the canvas width and a third
        // of its height. Leave 3.5 sigma on all sides for the widest blur.
        const int margin = int(std::ceil(3.5f * std::max(4.f, 12.f * plotPixels))) + 2;
        const VkDeviceSize capacity = 3 * VkDeviceSize(extent.width/2 + 2*margin + 2)
                                       * (extent.height/3 + 2*margin + 2);
        // Iris retires the old target before resizing. Reserve enough space for
        // any readout on this canvas so switching screens never waits on the GPU.
        if (view != target || capacity > scratchWords)
        {
            // Content scale can increase independently of the swapchain size.
            if (view == target)
                vkDeviceWaitIdle(device);
            scratchWords = capacity;
            if (scratch)
                allocator->destroyBuffer(scratch);
            scratch = allocator->createBuffer(sizeof(curve) + scratchWords * 4,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUsage::GpuOnly);
            if (!scratch)
                MANGO_EXCEPTION("Unable to allocate readout scratch buffer");
            VkDescriptorImageInfo image {VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL};
            VkDescriptorBufferInfo buffer {scratch.buffer, 0, VK_WHOLE_SIZE};
            VkWriteDescriptorSet writes[] = {
                {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &image},
                {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &buffer}
            };
            vkUpdateDescriptorSets(device, 2, writes, 0, nullptr);
            target = view;
            size = extent;
        }
        // The curve occupies the buffer prefix. Blur rows start after it.
        VkMemoryBarrier upload {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        upload.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        upload.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            0, 1, &upload, 0, nullptr, 0, nullptr);
        vkCmdUpdateBuffer(cmd, scratch.buffer, 0, sizeof(curve), curve.data());
        upload.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        upload.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            0, 1, &upload, 0, nullptr, 0, nullptr);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
        auto render = [&](iris::Rect r, float height, bool trace)
        {
            if (!height || r.w <= 0 || r.h <= 0 || r.x < 0 || r.y < 0 ||
                r.x+r.w > int(extent.width) || r.y+r.h > int(extent.height) ||
                (!trace && VkDeviceSize(r.w)*r.h > scratchWords))
                return;
            const auto& style = theme::current;
            Params pc {r.x, r.y, r.w, r.h, trace ? -1 : 0, height, trace, trace ? margin : 0,
                       style.traceCore, style.traceInner, style.traceOuter};
            for (; pc.vertical < 2; ++pc.vertical)
            {
                VkMemoryBarrier barrier {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
                barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
                barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
                vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    0, 1, &barrier, 0, nullptr, 0, nullptr);
                vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
                vkCmdDispatch(cmd, (pc.width+2*pc.margin+15)/16, (pc.height+2*pc.margin+15)/16, 1);
            }
        };
        render(area, pixels, false);
        render(plot, plotPixels, true);
        pixels = plotPixels = 0;
    }
}
