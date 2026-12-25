/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#include "window.hpp"
#include "app.hpp"
#include "assets.hpp"
#include "theme.hpp"
#include <algorithm>
#include "renderer.hpp"

#include <mango/vulkan/vulkan.hpp>

namespace amber
{
    using namespace mango;
    using namespace mango::vulkan;

    namespace
    {
        struct AmberArgs
        {
            bool validate = false;
            bool info = false;
            bool sdr = false;
            std::string themeId = "v8";
        };

        void configureCommandLine(const CommandLine& commands, AmberArgs& args)
        {
            commands.usage("[options] [folder-or-archive]");

            commands.option("--theme", "theme directory name (default v8)",
                [&](std::string_view id) { args.themeId = id; });
            commands.flag("--info", "enable informational output",
                [&]() { args.info = true; });
            commands.flag("--validate", "enable Khronos validation layer",
                [&]() { args.validate = true; });
            commands.flag("--sdr", "force SDR swapchain",
                [&]() { args.sdr = true; });
        }
    }

    class AppWindow : public VulkanWindow
    {
    protected:
        std::string m_initial_path;
        SurfaceFormatIntent m_requestedFormat = SurfaceFormatIntent::HDR;
        std::unique_ptr<Renderer> m_renderer;
        std::unique_ptr<App> m_app;

    public:
        AppWindow(VulkanContext& context, std::string initial_path, const VulkanDeviceConfig& config)
            : VulkanWindow(context, 1280, 800, 0, &config)
            , m_initial_path(std::move(initial_path))
            , m_requestedFormat(config.surfaceFormatIntent)
        {
        }

        void onDeviceReady() override
        {
            logSurfaceFormats(*this, m_requestedFormat);
            m_renderer = std::make_unique<Renderer>(*this);
            try
            {
                m_renderer->initialize(theme::current);
            }
            catch (const std::exception& e)
            {
                if (theme::current.id == "v8")
                    throw;
                printLine(Print::Warning, "Theme failed: {}. Using V8.", e.what());
                theme::current = theme::load("v8");
                m_renderer = std::make_unique<Renderer>(*this);
                m_renderer->initialize(theme::current);
            }
            m_app = std::make_unique<App>(*this, *m_renderer);
            m_app->startup(m_initial_path);
        }

        void onClose() override { if (m_app) m_app->onClose(); }
        void onMouseMove(int x, int y) override { if (m_app) m_app->onMouseMove(x, y); }
        void onMouseClick(int x, int y, MouseButton button, int count) override
        {
            if (m_app) m_app->onMouseClick(x, y, button, count);
        }
        void onKeyRelease(Keycode code) override { if (m_app) m_app->onKeyRelease(code); }
        void onKeyPress(Keycode code, u32 mask) override { if (m_app) m_app->onKeyPress(code, mask); }
        void onDropFiles(const filesystem::FileIndex& index) override { if (m_app) m_app->onDropFiles(index); }
        void onResize(int width, int height) override { if (m_app) m_app->onResize(width, height); }
        void onFrame(const FrameInfo& info) override { if (m_app) m_app->onFrame(info); }
    };

    static Instance createVulkanInstance(bool enable_validation)
    {
        InstanceExtensionProperties instanceExtensionProperties;

        std::vector<const char*> enabledLayers;
        if (enable_validation)
            enabledLayers.push_back("VK_LAYER_KHRONOS_validation");

        std::vector<const char*> enabledExtensions = requiredSurfaceExtensions();
        if (instanceExtensionProperties.contains(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME))
            enabledExtensions.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);

        VkApplicationInfo applicationInfo =
        {
            .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
            .pApplicationName = "amber",
            .applicationVersion = 1,
            .pEngineName = "mango",
            .engineVersion = 1,
            .apiVersion = VK_MAKE_VERSION(1, 3, 0),
        };

        return Instance(applicationInfo, enabledLayers, enabledExtensions);
    }

    void runApp(const CommandLine& commands)
    {
        AmberArgs args;
        configureCommandLine(commands, args);
        if (!commands.parse())
            return;

        if (args.info)
            printEnable(Print::Info, true);

        assets::initialize();
        try
        {
            const auto ids = theme::discover();
            if (std::find(ids.begin(), ids.end(), args.themeId) == ids.end())
                MANGO_EXCEPTION("Unknown theme {}", args.themeId);
            theme::current = theme::load(args.themeId);
        }
        catch (const std::exception& e)
        {
            printLine(Print::Warning, "Theme failed: {}. Using V8.", e.what());
            theme::current = theme::load("v8");
        }

        std::string initial_path;
        if (!commands.positionals().empty())
            initial_path = commands.positionals()[0];

        VulkanDeviceConfig deviceConfig;
        applyRecommendedSurfaceFormats(deviceConfig,
            args.sdr ? SurfaceFormatIntent::SDR : SurfaceFormatIntent::HDR);
#if defined(MANGO_PLATFORM_MACOS)
        if (!args.sdr)
            deviceConfig.preferredFormats.insert(deviceConfig.preferredFormats.begin(),
                VkSurfaceFormatKHR {VK_FORMAT_R16G16B16A16_SFLOAT, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT});
#endif

        Instance instance = createVulkanInstance(args.validate);
        VulkanContext context(instance);
        AppWindow window(context, initial_path, deviceConfig);
        window.setTitle("Amber");

        EventLoopConfig config;
        config.mode = FrameMode::OnDemand;
        config.waitForFrame = true;

        EventLoop loop;
        loop.attach(window, config);
        loop.run();
    }
}
