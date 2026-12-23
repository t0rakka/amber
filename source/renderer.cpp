/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#include "renderer.hpp"
#include "assets.hpp"
#include "theme.hpp"

#include <mango/vulkan/allocator.hpp>
#include <mango/vulkan/colorspace.hpp>
#include <mango/vulkan/render_target.hpp>

namespace amber
{
    using namespace mango;
    using namespace mango::vulkan;

    struct Renderer::Impl
    {
        VulkanWindow& window;
        std::unique_ptr<Allocator> allocator;
        std::unique_ptr<RenderTarget> scene;
        std::unique_ptr<iris::Widgets> widgets;
        Swapchain::Frame frame;
        bool frame_active = false;
        bool recording = false;

        explicit Impl(VulkanWindow& window)
            : window(window)
        {
        }

        void ensureScene()
        {
            const VkExtent2D extent = window.swapchainExtent();
            if (!extent.width || !extent.height)
                return;
            if (scene && scene->extent().width == extent.width && scene->extent().height == extent.height)
                return;

            scene = std::make_unique<RenderTarget>(RenderTarget::CreateInfo {
                .device = window.device(),
                .allocator = allocator.get(),
                .queue = window.graphicsQueue(),
                .queueFamily = window.graphicsQueueFamilyIndex(),
                .format = RenderTargetFormat::Float16,
                .extent = extent,
            });
        }
    };

    Renderer::Renderer(VulkanWindow& window)
        : m_impl(std::make_unique<Impl>(window))
    {
    }

    Renderer::~Renderer()
    {
        if (m_impl && m_impl->window.device() != VK_NULL_HANDLE)
        {
            vkDeviceWaitIdle(m_impl->window.device());
            m_impl->widgets.reset();
            m_impl->scene.reset();
            m_impl->allocator.reset();
        }
    }

    void Renderer::initialize()
    {
        m_impl->allocator = std::make_unique<Allocator>(
            m_impl->window.instance(),
            m_impl->window.physicalDevice(),
            m_impl->window.device(),
            VK_API_VERSION_1_3);
        m_impl->ensureScene();
    }

    bool Renderer::beginFrame()
    {
        m_impl->ensureScene();
        m_impl->frame = m_impl->window.beginDraw();
        if (!m_impl->frame || !m_impl->scene || !*m_impl->scene)
            return false;

        VkCommandBuffer cmd = m_impl->window.commandBuffer(m_impl->frame.imageIndex());
        VkCommandBufferBeginInfo begin { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &begin);
        m_impl->recording = true;
        m_impl->frame_active = true;

        m_impl->scene->beginColorAttachment(cmd);

        VkRenderingAttachmentInfo color {
            .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .imageView = m_impl->scene->view(),
            .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .clearValue = { .color = { { theme::background, theme::background, theme::background, 1.0f } } },
        };
        VkRenderingInfo rendering {
            .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
            .renderArea = { .extent = m_impl->window.swapchainExtent() },
            .layerCount = 1,
            .colorAttachmentCount = 1,
            .pColorAttachments = &color,
        };
        vkCmdBeginRendering(cmd, &rendering);
        vkCmdEndRendering(cmd);
        m_impl->scene->endColorAttachment(cmd);

        VkMemoryBarrier read { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
        read.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        read.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &read, 0, nullptr, 0, nullptr);

        return true;
    }

    void Renderer::endFrame(int mouse_x, int mouse_y, const Overlay& overlay)
    {
        if (!m_impl->frame_active)
            return;

        VkCommandBuffer cmd = m_impl->window.commandBuffer(m_impl->frame.imageIndex());
        const VkExtent2D extent = m_impl->window.swapchainExtent();

        if (!m_impl->widgets)
        {
            iris::Device device {
                m_impl->window.physicalDevice(),
                m_impl->window.device(),
                m_impl->window.graphicsQueue(),
                m_impl->window.graphicsQueueFamilyIndex(),
                *m_impl->allocator
            };
            m_impl->widgets = std::make_unique<iris::Widgets>(device, assets::data(), theme::fontFile, theme::icons);
        }

        const bool hdr = isHDR(m_impl->window.swapchain().getSurfaceFormat());
        m_impl->widgets->begin(cmd, extent, m_impl->scene->view(), VK_NULL_HANDLE,
                               m_impl->window.getContentScale(), hdr, mouse_x, mouse_y);
        theme::apply(m_impl->widgets->colors);
        if (overlay)
            overlay(*m_impl->widgets, extent);

        vulkan::RenderTarget& output = m_impl->widgets->end(cmd, extent, m_impl->window.swapchain().frameIndex());
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 0, nullptr);

        auto options = defaultOutputOptions(m_impl->window.swapchain().getSurfaceFormat());
        options.tonemap = TonemapMode::None;
        output.resolve(cmd, m_impl->window.swapchain(), m_impl->frame.imageIndex(), &options);

        vkEndCommandBuffer(cmd);
        m_impl->recording = false;
        m_impl->frame.submitAndPresent(m_impl->window.graphicsQueue(), cmd);
        m_impl->frame_active = false;
    }

    int Renderer::width() const
    {
        return int(m_impl->window.swapchainExtent().width);
    }

    int Renderer::height() const
    {
        return int(m_impl->window.swapchainExtent().height);
    }
}
