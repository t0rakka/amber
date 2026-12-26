/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#pragma once

#include "engine/inspect.hpp"
#include "engine/job.hpp"
#include "renderer.hpp"
#include "audio/sound.hpp"

#include <mango/window/window.hpp>
#include <atomic>
#include <string>
#include <thread>
#include <vector>

namespace amber
{
    using mango::FrameInfo;
    using mango::Keycode;
    using mango::MouseButton;
    using mango::Window;
    using mango::u32;
    using mango::u64;

    class App
    {
    public:
        App(Window& window, Renderer& renderer);
        ~App();

        void startup(std::string_view initial_path = {});

        void onClose();
        void onMouseMove(int x, int y);
        void onMouseClick(int x, int y, MouseButton button, int count);
        void onKeyRelease(Keycode code);
        void onKeyPress(Keycode code, u32 mask);
        void onDropFiles(const mango::filesystem::FileIndex& index);
        void onResize(int width, int height);
        void onFrame(const FrameInfo& info);

    private:
        enum class Mode
        {
            None,
            Compress,
            Decompress,
        };

        enum class Screen
        {
            Idle,
            Scanning,
            CompressDialog,
            Working,
            Report,
            Decompress,
        };

        enum class ScanTarget { Compress, Browse, FastVerify, FullVerify };

        enum class JobKind
        {
            None,
            Compress,
            Extract,
            Verify,
        };

        void requestRedraw();
        void openPaths(const std::vector<std::string>& paths);
        void openArchive(const std::string& path);
        void selectFormat(OutputFormat format);
        void beginCompress();
        void beginExtract();
        void beginVerify(bool fast = false);
        void settleJob();
        void dismissReport();
        static std::string speedText(double speed);
        void updateInstruments();
        void updateSound();
        void drawSound(iris::Widgets& ui, int width);
        bool soundInput(MouseButton button, int count);
        void drawInstrument(iris::Widgets& ui);
        void drawReport(iris::Widgets& ui, int width, int height);
        void settleScan();
        void startArchiveScan(std::string path, ScanTarget target = ScanTarget::Browse);
        void startInputScan(std::vector<std::string> inputs);
        void draw(iris::Widgets& ui, VkExtent2D extent);
        void drawIdle(iris::Widgets& ui, int width, int height);
        void drawDialog(iris::Widgets& ui, int width, int height);
        void drawChanges(iris::Widgets& ui, int width, int height);
        void drawWorking(iris::Widgets& ui, int width, int height, const ProgressSnapshot& snap);
        void drawDecompress(iris::Widgets& ui, int width, int height);
        void drawScanning(iris::Widgets& ui, int width, int height);
        void drawHeader(iris::Widgets& ui, int width, const char* mode, const std::string& detail);
        void drawBar(iris::Widgets& ui, iris::Rect r, float fraction, iris::Color fill);
        iris::Color blockColor(const iris::Palette& colors, BlockState state) const;


        Window& m_window;
        Renderer& m_renderer;
        Job m_job;
        audio::Sound m_sound;
        iris::Rect m_speaker {}, m_volume {};
        bool m_volumeDrag = false;
        bool m_soundKey = false;
        u64 m_soundScan = 0;
        Mode m_mode = Mode::None;
        Screen m_screen = Screen::Idle;
        JobKind m_job_kind = JobKind::None;
        Keycode m_actionKey = mango::KEYCODE_NONE;
        int m_mouse_x = -1;
        int m_mouse_y = -1;
        bool m_shutdown = false;
        bool m_loop_running = false;
        std::thread m_scan_thread;
        std::atomic<bool> m_scan_running { false };
        std::atomic<u64> m_scan_current { 0 };
        std::atomic<u64> m_scan_total { 0 };
        std::string m_scan_label;
        std::string m_scan_error;
        ArchiveInfo m_scan_archive;
        InputScan m_scan_result;
        ScanTarget m_scan_target = ScanTarget::Compress;

        std::vector<std::string> m_inputs;
        std::string m_output;
        std::string m_status;
        InputScan m_scan;
        CompressOptions m_options = applyIntent(Intent::Balanced, {});
        iris::Rect m_format_btns[3] {};
        CompressOptions m_savedOptions[3];
        std::vector<std::string> m_methods;

        ArchiveInfo m_archive;
        std::vector<uint8_t> m_map_cells;
        ProgressSnapshot m_result;
        struct Meter
        {
            struct Sample { u64 time, bytes; double speed; };
            std::array<Sample, 32> history {};
            std::array<double, 482> pulse {};
            size_t count = 0;
            u64 lastTime = 0;
            u64 finishedAt = 0;
            double finalNeedle = 0;
            double needle = 0;
            double peak = 0;
            double range = 20;
            double graphRange = 20;
            double travel = 0;
        } m_meter;
        Instruments m_instruments {};
        double m_list_offset = 0;
        iris::Scrollbar m_list_bar;
        size_t m_review_columns = 0;
        struct ReviewLine
        {
            std::string text;
            bool reason;
        };
        std::vector<ReviewLine> m_review_lines;
        iris::Rect m_accept_btn {};

        iris::Rect m_themeButton {};
        std::string m_themeCursor;
        void cycleTheme();
        iris::Rect m_drop {};
        iris::Rect m_compress_btn {};
        iris::Rect m_cancel_btn {};
        iris::Rect m_extract_btn {};
        iris::Rect m_verify_btn {};
        iris::Rect m_fast_btn {};
        bool m_fast_verify = false;
        iris::Rect m_close_btn {};
        iris::Rect m_level_minus {};
        iris::Rect m_level_plus {};
        std::vector<iris::Rect> m_intent_btns;
        std::vector<iris::Rect> m_method_btns;
        iris::Rect m_store_toggle {};
        iris::Rect m_verify_write {};
        iris::Rect m_one_file {};
        iris::Rect m_threshold_minus {};
        iris::Rect m_threshold_plus {};
    };
}
