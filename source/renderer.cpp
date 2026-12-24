/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#include "renderer.hpp"
#include "assets.hpp"
#include "theme.hpp"

#include <mango/vulkan/allocator.hpp>
#include <mango/vulkan/compiler.hpp>
#include <mango/filesystem/file.hpp>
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

        VkPipeline pipeline = VK_NULL_HANDLE;
        VkPipelineLayout layout = VK_NULL_HANDLE;

        ~Impl()
        {
            if (pipeline)
                vkDestroyPipeline(window.device(), pipeline, nullptr);
            if (layout)
                vkDestroyPipelineLayout(window.device(), layout, nullptr);
        }

        void createInstruments()
        {
            const VkDevice device = window.device();
            Compiler compiler;
            auto vertex = compiler.compile(R"(
                #version 450
                void main()
                {
                    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
                    gl_Position = vec4(p * 2.0 - 1.0, 0, 1);
                })", ShaderStage::Vertex);
            filesystem::File file(assets::data(), "shaders/instruments.frag");
            auto fragment = compiler.compile(std::string_view(reinterpret_cast<const char*>(file.data()), file.size()), ShaderStage::Fragment);
            if (!vertex || !fragment)
                MANGO_EXCEPTION("Amber instruments: {} {}", vertex.log, fragment.log);

            VkPushConstantRange range {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Instruments)};
            VkPipelineLayoutCreateInfo info {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            info.pushConstantRangeCount = 1;
            info.pPushConstantRanges = &range;
            if (vkCreatePipelineLayout(device, &info, nullptr, &layout) != VK_SUCCESS)
                MANGO_EXCEPTION("Unable to create instrument layout");

            VkPipelineShaderStageCreateInfo stages[] = {
                {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT,
                    Compiler::createShaderModule(device, vertex), "main"},
                {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT,
                    Compiler::createShaderModule(device, fragment), "main"}
            };
            VkPipelineVertexInputStateCreateInfo vertices {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
            VkPipelineInputAssemblyStateCreateInfo assembly {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
            assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            VkPipelineViewportStateCreateInfo viewport {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
            viewport.viewportCount = viewport.scissorCount = 1;
            VkPipelineRasterizationStateCreateInfo raster {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
            raster.lineWidth = 1;
            VkPipelineMultisampleStateCreateInfo samples {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
            samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
            VkPipelineColorBlendAttachmentState color {};
            color.colorWriteMask = 15;
            VkPipelineColorBlendStateCreateInfo blend {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
            blend.attachmentCount = 1;
            blend.pAttachments = &color;
            VkDynamicState dynamic[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
            VkPipelineDynamicStateCreateInfo states {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
            states.dynamicStateCount = 2;
            states.pDynamicStates = dynamic;
            VkFormat format = scene->format();
            VkPipelineRenderingCreateInfo rendering {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
            rendering.colorAttachmentCount = 1;
            rendering.pColorAttachmentFormats = &format;
            VkGraphicsPipelineCreateInfo pipelineInfo {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
            pipelineInfo.pNext = &rendering;
            pipelineInfo.stageCount = 2;
            pipelineInfo.pStages = stages;
            pipelineInfo.pVertexInputState = &vertices;
            pipelineInfo.pInputAssemblyState = &assembly;
            pipelineInfo.pViewportState = &viewport;
            pipelineInfo.pRasterizationState = &raster;
            pipelineInfo.pMultisampleState = &samples;
            pipelineInfo.pColorBlendState = &blend;
            pipelineInfo.pDynamicState = &states;
            pipelineInfo.layout = layout;
            auto result = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline);
            for (auto& stage : stages)
                vkDestroyShaderModule(device, stage.module, nullptr);
            if (result != VK_SUCCESS)
                MANGO_EXCEPTION("Unable to create instrument pipeline");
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
        m_impl->createInstruments();
    }

    bool Renderer::beginFrame(const Instruments& instruments)
    {
        // beginDraw() recreates the swapchain and publishes the new extent.
        // Rebuild the scene target after that, or fullscreen draws into the old image.
        m_impl->frame = m_impl->window.beginDraw();
        if (!m_impl->frame)
            return false;
        m_impl->ensureScene();
        if (!m_impl->scene || !*m_impl->scene)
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
            .renderArea = { .extent = m_impl->scene->extent() },
            .layerCount = 1,
            .colorAttachmentCount = 1,
            .pColorAttachments = &color,
        };
        vkCmdBeginRendering(cmd, &rendering);
        if (instruments.width > 0)
        {
            const auto extent = rendering.renderArea.extent;
            VkViewport viewport {0, 0, float(extent.width), float(extent.height), 0, 1};
            vkCmdSetViewport(cmd, 0, 1, &viewport);
            vkCmdSetScissor(cmd, 0, 1, &rendering.renderArea);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_impl->pipeline);
            vkCmdPushConstants(cmd, m_impl->layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(instruments), &instruments);
            vkCmdDraw(cmd, 3, 1, 0, 0);
        }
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
