/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#include "renderer.hpp"
#include "readout_glow.hpp"
#include "assets.hpp"
#include "theme.hpp"

#include <mango/vulkan/allocator.hpp>
#include <mango/vulkan/compiler.hpp>
#include <mango/vulkan/texture_decoder.hpp>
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
        ReadoutGlow glow;
        Swapchain::Frame frame;
        bool frame_active = false;
        bool recording = false;

        explicit Impl(VulkanWindow& window)
            : window(window)
        {
        }

        VkPipeline pipeline = VK_NULL_HANDLE;
        VkPipelineLayout layout = VK_NULL_HANDLE;

        VkDescriptorSetLayout textures {};
        VkDescriptorPool pool {};
        VkDescriptorSet set {};
        VkSampler sampler {};
        ImageAllocation images[2] {};
        VkImageView views[2] {};

        ~Impl()
        {
            if (pipeline)
                vkDestroyPipeline(window.device(), pipeline, nullptr);
            if (layout)
                vkDestroyPipelineLayout(window.device(), layout, nullptr);
            const auto device = window.device();
            vkDestroyDescriptorPool(device, pool, nullptr);
            vkDestroyDescriptorSetLayout(device, textures, nullptr);
            vkDestroySampler(device, sampler, nullptr);
            for (int i = 0; i < 2; ++i)
            {
                vkDestroyImageView(device, views[i], nullptr);
                if (images[i])
                    allocator->destroyImage(images[i]);
            }
        }

        void loadTextures(const theme::Theme& style)
        {
            const auto device = window.device();
            auto check = [](VkResult result)
            {
                if (result != VK_SUCCESS)
                    MANGO_EXCEPTION("Theme texture setup failed ({})", int(result));
            };
            TextureDecoder decoder(window.physicalDevice(), device, window.graphicsQueue(),
                window.graphicsQueueFamilyIndex(), *allocator, {.compute = false});
            const std::string* paths[] = {&style.texture, &style.detail};
            for (int i = 0; i < 2; ++i)
            {
                const auto& path = *paths[i];
                filesystem::File file(assets::data(), path);
                TextureResult result;
                auto ticket = decoder.decode(file, path, [&](const TextureResult& ready) {
                    result = ready;
                }, TextureMipmapMode::Clamp);
                if (!ticket)
                    MANGO_EXCEPTION("{}: {}", path, ticket.error);
                decoder.wait();
                images[i] = result.image;
                if (result.status != TextureStatus::Ready)
                    MANGO_EXCEPTION("{}: {}", path, result.error);
                VkImageViewCreateInfo view {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
                view.image = images[i].image;
                view.viewType = VK_IMAGE_VIEW_TYPE_2D;
                view.format = result.info.format;
                view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, result.info.levels, 0, 1};
                check(vkCreateImageView(device, &view, nullptr, &views[i]));
            }
            VkSamplerCreateInfo sample {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
            sample.minFilter = sample.magFilter = VK_FILTER_LINEAR;
            sample.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
            sample.addressModeU = sample.addressModeV = sample.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            sample.maxLod = VK_LOD_CLAMP_NONE;
            check(vkCreateSampler(device, &sample, nullptr, &sampler));

            constexpr auto type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            VkDescriptorSetLayoutBinding binding {0, type, 2, VK_SHADER_STAGE_FRAGMENT_BIT};
            VkDescriptorSetLayoutCreateInfo desc {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            desc.bindingCount = 1;
            desc.pBindings = &binding;
            check(vkCreateDescriptorSetLayout(device, &desc, nullptr, &textures));
            VkDescriptorPoolSize size {type, 2};
            VkDescriptorPoolCreateInfo create {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            create.maxSets = create.poolSizeCount = 1;
            create.pPoolSizes = &size;
            check(vkCreateDescriptorPool(device, &create, nullptr, &pool));
            VkDescriptorSetAllocateInfo alloc {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            alloc.descriptorPool = pool;
            alloc.descriptorSetCount = 1;
            alloc.pSetLayouts = &textures;
            check(vkAllocateDescriptorSets(device, &alloc, &set));
            VkDescriptorImageInfo info[] = {
                {sampler, views[0], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                {sampler, views[1], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}
            };
            VkWriteDescriptorSet write {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 2, type, info};
            vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        }

        void createInstruments(const std::string& shader)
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
            filesystem::File file(assets::data(), shader);
            std::string source(reinterpret_cast<const char*>(file.data()), file.size());
            // Only the bundled meter is shared. No arbitrary filesystem includes.
            constexpr std::string_view meter = "#include <amber/meter.glsl>";
            if (auto pos = source.find(meter); pos != std::string::npos)
            {
                filesystem::File shared(assets::data(), "shaders/meter.glsl");
                source.replace(pos, meter.size(), reinterpret_cast<const char*>(shared.data()), shared.size());
            }
            auto fragment = compiler.compile(source, ShaderStage::Fragment);
            if (!vertex || !fragment)
                MANGO_EXCEPTION("Amber instruments: {} {}", vertex.log, fragment.log);

            VkPushConstantRange range {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Instruments)};
            VkPipelineLayoutCreateInfo info {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            if (textures)
            {
                info.setLayoutCount = 1;
                info.pSetLayouts = &textures;
            }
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
        }
    }

    void Renderer::initialize(const theme::Theme& style)
    {
        m_impl->allocator = std::make_unique<Allocator>(
            m_impl->window.instance(),
            m_impl->window.physicalDevice(),
            m_impl->window.device(),
            VK_API_VERSION_1_3);
        m_impl->ensureScene();
        if (!style.texture.empty())
            m_impl->loadTextures(style);
        m_impl->createInstruments(style.shader);
        m_impl->glow.initialize(m_impl->window.device(), *m_impl->allocator);
        iris::Device device {
            m_impl->window.physicalDevice(),
            m_impl->window.device(),
            m_impl->window.graphicsQueue(),
            m_impl->window.graphicsQueueFamilyIndex(),
            *m_impl->allocator
        };
        const char* icons[] = { style.art.c_str() };
        m_impl->widgets = std::make_unique<iris::Widgets>(device, assets::data(), style.font,
            std::span(icons, style.art.empty() ? 0 : 1));
    }

    void Renderer::switchTheme(const theme::Theme& style)
    {
        // Build before retiring the old resources so a bad shader is recoverable.
        Renderer candidate(m_impl->window);
        candidate.initialize(style);
        m_impl.swap(candidate.m_impl);
    }

    bool Renderer::beginFrame(const Instruments& instruments)
    {
        {
            const auto& d = instruments;
            auto& glow = m_impl->glow;
            glow.plot = theme::current.pulse && d.radius > 0 ?
                iris::Rect {int(d.x - .66f*d.radius), int(d.y + .04f*d.radius),
                            int(1.66f*d.radius), int(.70f*d.radius)} :
                iris::Rect {int(d.graphX), int(d.graphY), int(d.graphW), int(d.graphH)};
            glow.plotPixels = glow.plot.h > 0 ? .55f * m_impl->window.getContentScale() : 0.f;
        }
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
            if (m_impl->set)
                vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_impl->layout, 0, 1,
                    &m_impl->set, 0, nullptr);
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

    void Renderer::setPulse(const std::array<float, 482>& curve)
    {
        m_impl->glow.curve = curve;
    }

    void Renderer::glowReadout(iris::Rect area, int pixels)
    {
        m_impl->glow.area = area;
        m_impl->glow.pixels = float(pixels);
    }

    void Renderer::endFrame(int mouse_x, int mouse_y, const Overlay& overlay)
    {
        if (!m_impl->frame_active)
            return;

        VkCommandBuffer cmd = m_impl->window.commandBuffer(m_impl->frame.imageIndex());
        const VkExtent2D extent = m_impl->window.swapchainExtent();

        const bool hdr = isHDR(m_impl->window.swapchain().getSurfaceFormat());
        m_impl->widgets->begin(cmd, extent, m_impl->scene->view(), VK_NULL_HANDLE,
                               m_impl->window.getContentScale(), hdr, mouse_x, mouse_y);
        m_impl->widgets->colors = theme::current.palette;
        if (overlay)
            overlay(*m_impl->widgets, extent);

        vulkan::RenderTarget& output = m_impl->widgets->end(cmd, extent, m_impl->window.swapchain().frameIndex());
        m_impl->glow.apply(cmd, output.view(), extent);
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
