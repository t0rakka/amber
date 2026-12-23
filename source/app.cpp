/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#include "app.hpp"
#include "theme.hpp"
#include "engine/formats.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fmt/format.h>
#include <mango/core/compress.hpp>

namespace amber
{
    using namespace mango;
    using iris::Rect;

    namespace
    {
        std::string nativeName(std::string name)
        {
            for (char& c : name)
            {
                if (c == '\\')
                    c = '/';
            }
            return name;
        }

        std::string stripSlash(std::string path)
        {
            while (!path.empty() && (path.back() == '/' || path.back() == '\\'))
                path.pop_back();
            return path;
        }

        std::string archiveFromDrop(const std::string& path)
        {
            const std::string cleaned = stripSlash(path);
            if (!isDecompressiblePath(cleaned))
                return {};

            std::error_code error;
            if (std::filesystem::is_regular_file(cleaned, error))
                return cleaned;
            return {};
        }

        std::string defaultArchivePath(const std::vector<std::string>& inputs)
        {
            if (inputs.empty())
                return "result.hbs";

            std::filesystem::path first(stripSlash(inputs.front()));
            std::error_code error;
            if (std::filesystem::is_directory(first, error))
            {
                auto parent = first.parent_path();
                auto name = first.filename().string();
                if (name.empty() || name == ".")
                    name = "archive";
                return (parent / (name + ".hbs")).string();
            }

            auto parent = first.parent_path();
            if (inputs.size() == 1)
                return (parent / (first.stem().string() + ".hbs")).string();
            return (parent / "result.hbs").string();
        }

        std::string availablePath(const std::string& name, bool archive)
        {
            namespace fs = std::filesystem;
            const fs::path path(name);
            const auto base = archive ? path.stem() : path.filename();
            auto candidate = path;
            auto occupied = [](const fs::path& file)
            {
                std::error_code ec;
                return fs::exists(fs::symlink_status(file, ec));
            };
            for (int n = 2; occupied(candidate) || (archive && occupied(candidate.string() + ".partial")); ++n)
            {
                candidate = path.parent_path() / (base.string() + fmt::format(" ({})", n));
                if (archive)
                    candidate += path.extension();
            }
            return candidate.string();
        }

        std::string defaultExtractPath(const std::string& archive)
        {
            std::filesystem::path p(archive);
            return (p.parent_path() / p.stem()).string();
        }

        std::string methodLabel(u32 method)
        {
            try
            {
                return getCompressor(Compressor::Method(method)).name;
            }
            catch (...)
            {
                return "?";
            }
        }
    }

    App::App(Window& window, Renderer& renderer)
        : m_window(window)
        , m_renderer(renderer)
    {
        for (const Compressor& compressor : getCompressors())
            m_methods.push_back(compressor.name);

        auto it = std::find(m_methods.begin(), m_methods.end(), m_options.method);
        if (it != m_methods.end())
            m_method_index = int(it - m_methods.begin());
    }

    App::~App()
    {
        m_job.cancel();
        if (m_scan_thread.joinable())
            m_scan_thread.join();
    }

    void App::startup(std::string_view initial_path)
    {
        requestRedraw();
        if (!initial_path.empty())
            openPaths({ std::string(initial_path) });
    }

    void App::onClose()
    {
        m_shutdown = true;
        m_job.cancel();
    }

    void App::requestRedraw()
    {
        m_window.invalidate();
        m_window.requestFrameIn(0);
    }

    void App::openPaths(const std::vector<std::string>& paths)
    {
        if (paths.empty() || m_job.running() || m_scan_running)
            return;

        m_result = {};
        m_archive = {};
        m_status.clear();
        m_list_bar = {};
        // A running job already returned above. Extra drop entries that are
        // only the container's folder alias are ignored once an archive opens.

        std::vector<std::string> cleaned;
        for (std::string path : paths)
        {
            path = nativeName(std::move(path));
            cleaned.push_back(path);
        }

        for (const std::string& path : cleaned)
        {
            const std::string archive = archiveFromDrop(path);
            if (!archive.empty())
            {
                startArchiveScan(archive);
                return;
            }
        }

        startInputScan(std::move(cleaned));
    }

    void App::startArchiveScan(std::string path)
    {
        if (m_scan_thread.joinable())
            m_scan_thread.join();

        m_scan_is_archive = true;
        m_scan_label = "Scanning archive";
        m_scan_error.clear();
        m_scan_current = 0;
        m_scan_total = 0;
        m_scan_running = true;
        m_mode = Mode::Decompress;
        m_screen = Screen::Scanning;
        m_scan_thread = std::thread([this, path = std::move(path)] ()
        {
            try
            {
                m_scan_archive = inspectArchive(path, [this] (u64 current, u64 total)
                {
                    m_scan_current = current;
                    if (total)
                        m_scan_total = total;
                });
            }
            catch (Exception& e)
            {
                m_scan_error = e.what();
            }
            catch (const std::exception& e)
            {
                m_scan_error = e.what();
            }
            m_scan_running = false;
        });
        requestRedraw();
    }

    void App::startInputScan(std::vector<std::string> inputs)
    {
        if (m_scan_thread.joinable())
            m_scan_thread.join();

        m_inputs = std::move(inputs);
        m_output = availablePath(defaultArchivePath(m_inputs), true);
        m_options = applyIntent(Intent::Balanced, {});
        auto it = std::find(m_methods.begin(), m_methods.end(), m_options.method);
        m_method_index = it == m_methods.end() ? 0 : int(it - m_methods.begin());
        m_scan_is_archive = false;
        m_scan_label = "Scanning files";
        m_scan_error.clear();
        m_scan_current = 0;
        m_scan_total = 0;
        m_scan_running = true;
        m_mode = Mode::Compress;
        m_screen = Screen::Scanning;
        m_scan_thread = std::thread([this] ()
        {
            try
            {
                m_scan_result = scanInputs(m_inputs, [this] (u64 current, u64 total)
                {
                    m_scan_current = current;
                    if (total)
                        m_scan_total = total;
                });
            }
            catch (Exception& e)
            {
                m_scan_error = e.what();
            }
            catch (const std::exception& e)
            {
                m_scan_error = e.what();
            }
            m_scan_running = false;
        });
        requestRedraw();
    }

    void App::settleScan()
    {
        if (m_scan_running || m_screen != Screen::Scanning)
            return;

        if (m_scan_thread.joinable())
            m_scan_thread.join();

        if (!m_scan_error.empty())
        {
            m_status = m_scan_error;
            m_mode = Mode::None;
            m_screen = Screen::Idle;
            return;
        }

        if (m_scan_is_archive)
        {
            m_archive = std::move(m_scan_archive);
            m_output = availablePath(defaultExtractPath(m_archive.path), false);
            m_list_offset = 0;
            m_mode = Mode::Decompress;
            m_screen = Screen::Decompress;
        }
        else
        {
            m_scan = m_scan_result;
            m_screen = Screen::CompressDialog;
        }
    }

    void App::openArchive(const std::string& path)
    {
        startArchiveScan(path);
    }

    void App::beginCompress()
    {
        if (m_inputs.empty())
            return;
        if (m_method_index >= 0 && m_method_index < int(m_methods.size()))
            m_options.method = m_methods[size_t(m_method_index)];
        m_output = availablePath(defaultArchivePath(m_inputs), true);
        m_job.startCompress(m_inputs, m_output, m_options);
        m_job_kind = JobKind::Compress;
        m_mode = Mode::Compress;
        m_result = {};
        m_screen = Screen::Working;
        requestRedraw();
    }

    void App::beginExtract()
    {
        if (m_archive.path.empty())
            return;
        m_output = availablePath(defaultExtractPath(m_archive.path), false);
        m_job.startExtract(m_archive.path, m_output, true);
        m_job_kind = JobKind::Extract;
        m_mode = Mode::Decompress;
        m_result = {};
        m_screen = Screen::Working;
        requestRedraw();
    }

    void App::beginVerify()
    {
        if (m_archive.path.empty())
            return;
        m_job.startVerify(m_archive.path);
        m_job_kind = JobKind::Verify;
        m_mode = Mode::Decompress;
        m_result = {};
        m_screen = Screen::Working;
        requestRedraw();
    }

    void App::settleJob()
    {
        if (m_screen != Screen::Working || m_job.running())
            return;

        m_result = m_job.progress().takeResult();
        // Keep only summary data once the live visualization has stopped.
        m_result.blocks = std::vector<BlockView>();
        m_result.small_fills = std::vector<SmallFill>();
        if (m_job_kind != JobKind::Compress)
        {
            applyVerifyReport(m_archive, m_result.verify);
            m_result.verify.files = std::vector<VerifyFileResult>();
        }
        m_screen = Screen::Report;
    }

    void App::dismissReport()
    {
        if (m_job_kind == JobKind::Compress)
        {
            m_result = {};
            m_mode = Mode::None;
            m_screen = Screen::Idle;
        }
        else
        {
            m_output = availablePath(defaultExtractPath(m_archive.path), false);
            m_screen = Screen::Decompress;
        }
        requestRedraw();
    }

    void App::onMouseMove(int x, int y)
    {
        m_mouse_x = x;
        m_mouse_y = y;
        if (m_list_bar.held)
        {
            m_list_bar.input(iris::Scrollbar::Event::Move, x, y);
            m_list_offset = m_list_bar.offset;
        }
        requestRedraw();
    }

    void App::onMouseClick(int x, int y, MouseButton button, int count)
    {
        MANGO_UNREFERENCED(count);
        m_mouse_x = x;
        m_mouse_y = y;

        if (button == MOUSEBUTTON_WHEEL && m_screen == Screen::Decompress)
        {
            m_list_offset = std::max(0.0, m_list_offset - count / 40.0);
            requestRedraw();
            return;
        }

        if (button == MOUSEBUTTON_LEFT && count == 0)
        {
            if (m_list_bar.input(iris::Scrollbar::Event::Release, x, y))
            {
                m_list_offset = m_list_bar.offset;
                requestRedraw();
                return;
            }
        }

        if (button == MOUSEBUTTON_LEFT && count > 0)
        {
            if (m_screen == Screen::Decompress && m_list_bar.input(iris::Scrollbar::Event::Press, x, y))
            {
                m_list_offset = m_list_bar.offset;
                requestRedraw();
                return;
            }

            if (m_screen == Screen::CompressDialog)
            {
                for (size_t i = 0; i < m_intent_btns.size(); ++i)
                {
                    if (m_intent_btns[i].contains(x, y))
                    {
                        m_options = applyIntent(Intent(i), m_options);
                        auto it = std::find(m_methods.begin(), m_methods.end(), m_options.method);
                        if (it != m_methods.end())
                            m_method_index = int(it - m_methods.begin());
                        requestRedraw();
                        return;
                    }
                }
                for (size_t i = 0; i < m_method_btns.size(); ++i)
                {
                    if (m_method_btns[i].contains(x, y))
                    {
                        m_method_index = int(i);
                        m_options.method = m_methods[i];
                        if (m_options.method == "none")
                            m_options = applyIntent(Intent::StoreOnly, m_options);
                        else if (!m_options.store_threshold)
                        {
                            const auto method = m_options.method;
                            m_options = applyIntent(Intent::Balanced, m_options);
                            m_options.method = method;
                        }
                        requestRedraw();
                        return;
                    }
                }
                if (m_options.store_threshold && m_level_minus.contains(x, y))
                {
                    m_options.level = std::max(0, m_options.level - 1);
                    requestRedraw();
                    return;
                }
                if (m_options.store_threshold && m_level_plus.contains(x, y))
                {
                    m_options.level = std::min(10, m_options.level + 1);
                    requestRedraw();
                    return;
                }
                if (m_options.store_threshold && m_store_toggle.contains(x, y))
                {
                    // Mango reserves zero for storing every block uncompressed.
                    m_options.store_threshold = m_options.store_threshold < 100 ? 100 :
                        (m_options.intent == Intent::SmallArchive ? 98 : 95);
                    requestRedraw();
                    return;
                }
                if (m_compress_btn.contains(x, y))
                {
                    beginCompress();
                    return;
                }
                if (m_cancel_btn.contains(x, y))
                {
                    m_screen = Screen::Idle;
                    requestRedraw();
                    return;
                }
            }
            else if (m_screen == Screen::Working)
            {
                if (m_cancel_btn.contains(x, y) && m_job.running())
                {
                    m_job.cancel();
                    requestRedraw();
                    return;
                }
            }
            else if (m_screen == Screen::Report && m_close_btn.contains(x, y))
            {
                dismissReport();
                return;
            }
            else if (m_screen == Screen::Decompress)
            {
                if (m_extract_btn.contains(x, y))
                {
                    beginExtract();
                    return;
                }
                if (m_verify_btn.contains(x, y))
                {
                    beginVerify();
                    return;
                }
                if (m_close_btn.contains(x, y))
                {
                    m_screen = Screen::Idle;
                    m_mode = Mode::None;
                    requestRedraw();
                    return;
                }
            }
        }
        requestRedraw();
    }

    void App::onKeyRelease(Keycode code)
    {
        if (m_actionKey == code)
            m_actionKey = KEYCODE_NONE;
    }

    void App::onKeyPress(Keycode code, u32 mask)
    {
        MANGO_UNREFERENCED(mask);
        if (code == KEYCODE_RETURN || code == KEYCODE_ENTER || code == KEYCODE_ESC)
        {
            if (m_actionKey != KEYCODE_NONE)
                return;
            m_actionKey = code;
        }
        if (m_screen == Screen::Report && (code == KEYCODE_ESC || code == KEYCODE_RETURN || code == KEYCODE_ENTER))
        {
            dismissReport();
            return;
        }
        if (code == KEYCODE_ESC)
        {
            if (m_job.running())
                m_job.cancel();
            else if (m_screen == Screen::Working || m_screen == Screen::Scanning)
                return;
            else if (m_screen != Screen::Idle)
            {
                m_screen = Screen::Idle;
                m_mode = Mode::None;
                requestRedraw();
            }
            else
                m_window.requestQuit();
        }
        else if ((code == KEYCODE_RETURN || code == KEYCODE_ENTER) && m_screen == Screen::CompressDialog)
        {
            beginCompress();
        }
        else if ((code == KEYCODE_RETURN || code == KEYCODE_ENTER) && m_screen == Screen::Decompress)
        {
            beginExtract();
        }
        else if (code == KEYCODE_F)
        {
            m_window.toggleFullscreen();
        }
    }

    void App::onDropFiles(const mango::filesystem::FileIndex& index)
    {
        std::vector<std::string> paths;
        for (size_t i = 0; i < index.size(); ++i)
            paths.push_back(index[i].name);
        openPaths(paths);
    }

    void App::onResize(int width, int height)
    {
        MANGO_UNREFERENCED(width);
        MANGO_UNREFERENCED(height);
        requestRedraw();
    }

    void App::onFrame(const FrameInfo& info)
    {
        MANGO_UNREFERENCED(info);
        if (!m_window.isRunning())
            return;

        m_loop_running = true;

        settleScan();
        settleJob();
        if (m_screen == Screen::Scanning || m_screen == Screen::Working)
            m_window.requestFrameIn(1.0 / 30.0);

        switch (m_screen)
        {
            case Screen::Scanning: m_window.setTitle("Amber — scanning"); break;
            case Screen::Working: m_window.setTitle(m_job_kind == JobKind::Verify ? "Amber — verify" :
                m_mode == Mode::Decompress ? "Amber — decompress" : "Amber — compress"); break;
            case Screen::Report: m_window.setTitle(fmt::format("Amber — {}", phaseName(m_result.phase))); break;
            case Screen::Decompress: m_window.setTitle(fmt::format("Amber — {}", m_archive.path)); break;
            case Screen::CompressDialog: m_window.setTitle("Amber — compress"); break;
            case Screen::Idle: m_window.setTitle("Amber"); break;
        }

        if (!m_renderer.beginFrame())
            return;

        m_renderer.endFrame(m_mouse_x, m_mouse_y, [&](iris::Widgets& ui, VkExtent2D extent)
        {
            draw(ui, extent);
        });
    }

    void App::drawBar(iris::Widgets& ui, Rect r, float fraction, iris::Color fill)
    {
        fraction = std::clamp(fraction, 0.0f, 1.0f);
        ui.canvas.draw(r, ui.colors.idle, std::max(1, ui.px(1)));
        const int w = int(std::round((r.w - 2) * fraction));
        if (w > 0)
            ui.canvas.draw({ r.x + 1, r.y + 1, w, std::max(1, r.h - 2) }, fill);
    }

    iris::Color App::blockColor(const iris::Palette& colors, const BlockView& block) const
    {
        switch (block.state)
        {
            case BlockState::Pending: return colors.idle;
            case BlockState::Reading: return colors.lavender;
            case BlockState::Compressing: return colors.yellow;
            case BlockState::Writing: return theme::amber_fill;
            case BlockState::Done: return colors.mint;
            case BlockState::Stored: return colors.quiet;
            case BlockState::Fused: return colors.muted;
        }
        return colors.idle;
    }

    void App::draw(iris::Widgets& ui, VkExtent2D extent)
    {
        const int width = int(extent.width);
        const int height = int(extent.height);
        ui.canvas.preview({ 0, 0, width, height }, extent);

        switch (m_screen)
        {
            case Screen::Idle: drawIdle(ui, width, height); break;
            case Screen::Scanning: drawScanning(ui, width, height); break;
            case Screen::CompressDialog: drawDialog(ui, width, height); break;
            case Screen::Report: drawReport(ui, width, height); break;
            case Screen::Working: drawWorking(ui, width, height, m_job.snapshot()); break;
            case Screen::Decompress: drawDecompress(ui, width, height); break;
        }
    }

    void App::drawIdle(iris::Widgets& ui, int width, int height)
    {
        const auto& c = ui.colors;
        auto px = [&](int n) { return ui.px(n); };
        // Fill a typical window with the 3:2 photograph. Limit cropping
        // on ultrawide and portrait displays to keep the cubes in view.
        ui.canvas.draw({0, 0, width, height}, iris::Color(0.002f, 0.002f, 0.003f, 1));
        const int artWidth = std::min(std::max(width, height * 3 / 2), std::min(width * 5 / 4, height * 9 / 5));
        const int artHeight = artWidth * 2 / 3;
        ui.canvas.icon({(width - artWidth) / 2, (height - artHeight) / 2, artWidth, artHeight}, 0);

        const int w = std::min(px(480), width - px(24));
        const int h = px(m_status.empty() ? 82 : 110);
        m_drop = {(width - w) / 2, std::max(0, height - h - std::min(px(38), height / 20)), w, h};
        ui.canvas.draw(m_drop, iris::Color(0, 0, 0, 0.84f));
        ui.label(width / 2, m_drop.y + px(22), "AMBER", c.yellow, 16, true);
        ui.label(width / 2, m_drop.y + px(46), "Drop files or folders to compress", c.white, 15, true);
        ui.label(width / 2, m_drop.y + px(65), "Drop an archive to inspect, verify or extract", c.muted, 13, true);
        if (!m_status.empty())
            ui.caption({m_drop.x + px(12), m_drop.y + px(80), w - px(24), px(22)}, m_status, c.yellow, 12);
    }

    void App::drawDialog(iris::Widgets& ui, int width, int height)
    {
        const auto& c = ui.colors;
        auto px = [&](int n) { return ui.px(n); };

        drawHeader(ui, width, "COMPRESS", "Create archive");

        int y = px(68);
        ui.label(px(24), y, "Inputs", c.muted, 12);
        y += px(22);
        const size_t show = std::min(m_inputs.size(), size_t(std::clamp((height - px(530)) / px(20), 0, 4)));
        for (size_t i = 0; i < show; ++i)
        {
            ui.caption({ px(24), y, width - px(48), px(20) }, m_inputs[i], c.white, 13);
            y += px(20);
        }
        if (m_inputs.size() > show)
        {
            ui.label(px(24), y + px(8), fmt::format("+ {} more", m_inputs.size() - show), c.muted, 12);
            y += px(20);
        }

        y += px(16);
        ui.label(px(24), y, fmt::format("{} files, {} to compress", m_scan.files, formatBytes(m_scan.bytes)), c.white, 14);
        y += px(22);
        ui.caption({ px(24), y, width - px(48), px(20) }, "Output  " + m_output, c.muted, 12);
        y += px(36);

        ui.label(px(24), y, "Intent", c.muted, 12);
        y += px(22);
        const auto preset = applyIntent(m_options.intent, {});
        const bool custom = preset.method != m_options.method || preset.level != m_options.level ||
                            preset.store_threshold != m_options.store_threshold;
        m_intent_btns.assign(4, {});
        const char* intents[] = { "Balanced", "Fast extract", "Small archive", "Store only" };
        const int intent_w = (width - px(48) - px(18)) / 4;
        for (int i = 0; i < 4; ++i)
        {
            m_intent_btns[size_t(i)] = { px(24) + i * (intent_w + px(6)), y, intent_w, px(32) };
            ui.button(m_intent_btns[size_t(i)], intents[i], !custom && int(m_options.intent) == i, true, 12);
        }
        y += px(40);
        ui.label(px(24), y, custom ? "Custom settings" : intentHint(m_options.intent), c.muted, 12);
        y += px(28);

        ui.label(px(24), y, "Method", c.muted, 12);
        y += px(22);
        m_method_btns.assign(m_methods.size(), {});
        int x = px(24);
        int row_h = px(28);
        for (size_t i = 0; i < m_methods.size(); ++i)
        {
            const int bw = std::max(px(64), int(m_methods[i].size()) * px(9) + px(18));
            if (x + bw > width - px(24))
            {
                x = px(24);
                y += row_h + px(6);
            }
            m_method_btns[i] = { x, y, bw, row_h };
            ui.button(m_method_btns[i], m_methods[i], int(i) == m_method_index, true, 12);
            x += bw + px(6);
        }
        y += row_h + px(20);

        ui.label(px(24), y + px(12), "Level", c.muted, 12);
        m_level_minus = { px(80), y, px(32), px(28) };
        m_level_plus = { px(160), y, px(32), px(28) };
        ui.button(m_level_minus, "−", false, m_options.store_threshold && m_options.level > 0, 14);
        ui.label(px(128), y + px(14), fmt::format("{}", m_options.level), c.white, 14, true);
        ui.button(m_level_plus, "+", false, m_options.store_threshold && m_options.level < 10, 14);

        m_store_toggle = { px(220), y, px(220), px(28) };
        if (m_options.store_threshold)
            ui.toggle(m_store_toggle, "Keep poorly compressed raw", m_options.store_threshold < 100);
        else
            ui.caption(m_store_toggle, "Compression disabled", c.muted, 12);
        y += px(52);

        m_compress_btn = { px(24), height - px(64), px(160), px(36) };
        m_cancel_btn = { px(196), height - px(64), px(120), px(36) };
        ui.button(m_compress_btn, "Compress", true, true, 14);
        ui.button(m_cancel_btn, "Cancel", false, true, 14);
        MANGO_UNREFERENCED(y);
    }

    void App::drawWorking(iris::Widgets& ui, int width, int height, const ProgressSnapshot& snap)
    {
        const auto& c = ui.colors;
        auto px = [&](int n) { return ui.px(n); };

        const bool compress = m_job_kind == JobKind::Compress;
        drawHeader(ui, width, compress ? "COMPRESS" : m_job_kind == JobKind::Verify ? "VERIFY" : "DECOMPRESS", snap.archive);
        const int left = px(20);
        const int w = width - 2 * left;
        const int bottom = height - px(64);
        const bool cancelling = m_job.progress().cancelled();
        ui.caption({left, px(58), w, px(26)}, cancelling ? "Cancelling…" : snap.message, c.white, 14);
        drawBar(ui, {left, px(92), w - px(80), px(18)}, float(snap.fraction), c.yellow);
        ui.label(width - px(52), px(101), fmt::format("{:.1f}%", snap.fraction * 100), c.white, 12, true);

        int y = px(124);
        auto line = [&](const std::string& text)
        {
            if (y + px(26) <= bottom)
                ui.caption({left, y, w, px(26)}, text, c.white, 13);
            y += px(26);
        };
        line(fmt::format("{} / {}    ·    {} files    ·    {} / {} blocks",
            formatBytes(snap.bytes_done), formatBytes(snap.bytes_in), snap.files, snap.blocks_done, snap.blocks_total));
        line(fmt::format("Elapsed  {}    ·    Average  {:.1f} MiB/s    ·    ETA  {}",
            formatDuration(snap.elapsed_ms), snap.speed_mbs,
            snap.eta_s > 0 ? formatDuration(u64(snap.eta_s * 1000)) : "—"));
        if (compress)
            line(fmt::format("{}    ·    Output  {}    ·    Ratio  {}", snap.method, formatBytes(snap.bytes_out),
                snap.bytes_done ? fmt::format("{:.1f}%", snap.ratio * 100) : "—"));

        if (w > 0 && !snap.worker_views.empty() && y + px(64) <= bottom)
        {
            const size_t count = snap.worker_views.size();
            const auto busy = std::count_if(snap.worker_views.begin(), snap.worker_views.end(),
                [](const WorkerView& worker) { return worker.busy; });
            line(fmt::format("Active tasks    {} / {}", busy, count));
            for (size_t i = 0; i < count; ++i)
            {
                const int x = int(i * w / count);
                const int end = int((i + 1) * w / count);
                ui.canvas.draw({left + x, y, std::max(1, end - x - 1), px(15)},
                    snap.worker_views[i].busy ? c.yellow : c.idle);
            }
            y += px(30);
        }

        if (w > 0 && !snap.blocks.empty() && y + px(80) <= bottom)
        {
            line("Blocks");
            const int h = std::min(px(130), bottom - y - px(10));
            // Group adjacent blocks once individual cells would be too small.
            const size_t count = snap.blocks.size();
            const int cols = std::max(1, std::min(w / px(5), int(std::ceil(std::sqrt(double(count) * w / h)))));
            const int rows = std::max(1, std::min(h / px(5), int((count + cols - 1) / cols)));
            const size_t cells = std::min(count, size_t(cols * rows));
            for (size_t i = 0; i < cells; ++i)
            {
                const int x = int(i % cols) * w / cols;
                const int top = int(i / cols) * h / rows;
                ui.canvas.draw({left + x, y + top, std::max(1, w / cols - 1), std::max(1, h / rows - 1)},
                    blockColor(c, snap.blocks[i * count / cells]));
            }
            y += h + px(10);
        }

        if (!snap.small_fills.empty() && y + px(48) <= bottom)
        {
            line(fmt::format("{} small files in {} blocks", snap.small_files, snap.small_fills.size()));
            for (const auto& fill : snap.small_fills)
            {
                if (y + px(20) > bottom)
                    break;
                drawBar(ui, {left, y, w - px(166), px(14)}, fill.capacity ? float(fill.bytes) / fill.capacity : 0,
                    blockColor(c, snap.blocks[fill.block_index]));
                ui.caption({width - px(170), y, px(150), px(14)},
                    fmt::format("{} files  {}", fill.files, formatBytes(fill.bytes)), c.muted, 11);
                y += px(20);
            }
        }

        m_cancel_btn = {width - px(140), height - px(48), px(120), px(32)};
        ui.button(m_cancel_btn, "Cancel", false, !cancelling, 13);
    }

    void App::drawReport(iris::Widgets& ui, int width, int height)
    {
        const auto& c = ui.colors;
        auto px = [&](int n) { return ui.px(n); };
        const auto& r = m_result;
        const bool compress = m_job_kind == JobKind::Compress;
        const bool extract = m_job_kind == JobKind::Extract;
        const bool success = r.phase == Phase::Done;
        const char* action = compress ? "Compression" : extract ? "Extraction" : "Verification";
        const char* outcome = !success ? (r.phase == Phase::Cancelled ? "cancelled" : "failed") :
            !compress && !extract && !r.verify.checked ? "unavailable" : "complete";
        drawHeader(ui, width, "REPORT", r.archive);
        const int left = px(20);
        const int w = width - 2 * left;
        const auto accent = !success || (!compress && !extract && !r.verify.checked) ? c.yellow : c.mint;
        ui.caption({left, px(64), w, px(32)}, fmt::format("{} {}", action, outcome), accent, 18);
        int y = px(108);
        auto row = [&](const char* name, const std::string& value)
        {
            const int h = px(32);
            if (y + h > height - px(60))
                return;
            ui.canvas.draw({left, y, w, h - 1}, c.panel);
            ui.caption({left + px(10), y, px(114), h}, name, c.muted, 12);
            ui.caption({left + px(130), y, w - px(140), h}, value, c.white, 13);
            y += h;
        };

        if (!success || (!compress && !extract && !r.verify.checked))
            row("Status", r.message);
        if (extract || compress)
            row("Destination", m_output);
        if (r.verify.ran)
            row("Checksums", fmt::format("{} passed    {} failed    {} skipped",
                r.verify.checked - r.verify.errors, r.verify.errors, r.verify.skipped));
        row("Contents", fmt::format("{} files    {} folders    {}", r.files, r.folders, formatBytes(r.bytes_in)));
        row("Processed", formatBytes(r.bytes_done));
        row("Elapsed", formatDuration(r.elapsed_ms));
        row("Average", r.elapsed_ms ? fmt::format("{:.1f} MiB/s", r.bytes_done * 1000.0 / (1048576 * double(r.elapsed_ms))) : "—");
        if (compress)
        {
            if (success)
            {
                row("Archive", formatBytes(r.bytes_out));
                if (r.bytes_in)
                    row("Size ratio", fmt::format("{:.1f}% of original", 100.0 * r.bytes_out / r.bytes_in));
            }
            row("Method", r.method == "none" ? "Store only" : fmt::format("{}    level {}", r.method, r.level));
            row("Timing", fmt::format("Scan  {}    Write  {}", formatDuration(r.scan_ms), formatDuration(r.compress_ms)));
        }
        if (r.blocks_total)
            row("Blocks", fmt::format("{} / {}", r.blocks_done, r.blocks_total));
        m_close_btn = {width - px(170), height - px(48), px(150), px(32)};
        ui.button(m_close_btn, compress ? "Done" : "Back to archive", true, true, 13);
    }

    void App::drawHeader(iris::Widgets& ui, int width, const char* mode, const std::string& detail)
    {
        const auto& c = ui.colors;
        auto px = [&](int n) { return ui.px(n); };
        ui.canvas.draw({ 0, 0, width, px(48) }, c.panel);
        ui.label(px(18), px(24), "AMBER", c.yellow, 16);
        ui.label(px(92), px(24), mode, c.white, 13);
        ui.caption({ px(210), px(12), width - px(230), px(24) }, detail, c.muted, 12);
    }

    iris::Color App::archiveBlockColor(const iris::Palette& colors, const mango::filesystem::hbs::Block& block) const
    {
        if (block.uncompressed == 0 && block.compressed == 0)
            return colors.lavender;
        if (block.method == Compressor::NONE)
            return colors.quiet;
        if (!block.uncompressed)
            return colors.idle;
        const float ratio = float(block.compressed) / float(block.uncompressed);
        if (ratio < 0.5f)
            return colors.mint;
        if (ratio < 0.9f)
            return colors.yellow;
        return theme::amber_fill;
    }

    void App::drawDecompress(iris::Widgets& ui, int width, int height)
    {
        const auto& c = ui.colors;
        auto px = [&](int n) { return ui.px(n); };
        const iris::Color fail { 0.86f, 0.28f, 0.22f, 1 };

        drawHeader(ui, width, "DECOMPRESS", m_archive.path);

        int y = px(58);
        const double ratio = m_archive.uncompressed_bytes
            ? double(m_archive.archive_bytes) / double(m_archive.uncompressed_bytes) : 1.0;

        const int stats_h = px(92);
        ui.canvas.draw({ px(16), y, width - px(32), stats_h }, c.panel);
        const int col = (width - px(48)) / 4;
        auto stat = [&](int column, int row, const char* name, const std::string& value)
        {
            const int sx = px(28) + column * col;
            const int sy = y + px(16) + row * px(36);
            ui.label(sx, sy, name, c.muted, 11);
            ui.label(sx, sy + px(16), value, c.white, 13);
        };
        stat(0, 0, "Archive", formatBytes(m_archive.archive_bytes));
        stat(1, 0, "Contents", formatBytes(m_archive.uncompressed_bytes));
        stat(2, 0, "Ratio", fmt::format("{:.1f}%", ratio * 100.0));
        stat(3, 0, "Index", formatBytes(m_archive.index_bytes));
        stat(0, 1, "Files", fmt::format("{}", m_archive.files));
        stat(1, 1, "Folders", fmt::format("{}", m_archive.folders));
        stat(2, 1, "Blocks", fmt::format("{}", m_archive.blocks));
        stat(3, 1, "Payload", formatBytes(m_archive.summary.payload_compressed));
        y += stats_h + px(10);

        ui.label(px(20), y, "Ratio", c.muted, 11);
        drawBar(ui, { px(70), y - px(8), width - px(200), px(16) }, float(std::min(1.0, ratio)), c.mint);
        ui.label(width - px(64), y, fmt::format("{:.1f}%", ratio * 100.0), c.white, 12, true);
        y += px(22);

        const auto& verification = m_result.verify;
        if (verification.ran)
        {
            Rect banner { px(16), y, width - px(32), px(32) };
            const bool checked = verification.checked != 0;
            ui.canvas.draw(banner, !checked ? c.idle : verification.passed ? c.mint : fail);
            ui.caption({px(28), y, width - px(56), px(32)},
                fmt::format("Checksums    {} passed    {} failed    {} skipped",
                    verification.checked - verification.errors, verification.errors, verification.skipped),
                checked ? c.ink : c.white, 13);
            y += px(40);
        }

        ui.label(px(20), y, m_archive.hbs ? "Block summary" : "Container", c.muted, 11);
        y += px(16);
        if (!m_archive.hbs)
        {
            ui.label(px(20), y, "Per-file extract through the Mango container index", c.muted, 12);
            y += px(22);
        }
        else if (!m_archive.blocks_info.empty())
        {
            Rect map { px(20), y, width - px(40), px(42) };
            ui.canvas.draw(map, c.panel);
            const int count = int(m_archive.blocks_info.size());
            const int cells = std::max(1, std::min(count, map.w));
            const int cw = std::max(1, map.w / cells);
            for (int cell = 0; cell < cells; ++cell)
            {
                const int begin = cell * count / cells;
                const int end = std::max(begin + 1, (cell + 1) * count / cells);
                iris::Color color = archiveBlockColor(c, m_archive.blocks_info[size_t(begin)]);
                for (int i = begin; i < end && i < count; ++i)
                {
                    const auto& block = m_archive.blocks_info[size_t(i)];
                    if (block.uncompressed && block.compressed * 2 > block.uncompressed)
                        color = archiveBlockColor(c, block);
                }
                ui.canvas.draw({ map.x + cell * cw, map.y + 2, std::max(1, cw - 1), map.h - 4 }, color);
            }
            y += px(50);
        }

        if (m_archive.hbs && height - y > px(190))
        {
            ui.label(px(20), y, fmt::format("compressed {}   stored {}   fused {}   split files {}   empty {}",
                m_archive.summary.compressed_blocks,
                m_archive.summary.stored_blocks,
                m_archive.summary.fused_blocks,
                m_archive.summary.split_files,
                m_archive.summary.empty_blocks), c.muted, 11);
            y += px(16);
            ui.label(px(20), y, fmt::format("block payload {} → {}    smallest {}    largest {}",
                formatBytes(m_archive.summary.payload_uncompressed),
                formatBytes(m_archive.summary.payload_compressed),
                formatBytes(m_archive.summary.smallest_block),
                formatBytes(m_archive.summary.largest_block)), c.muted, 11);
            y += px(18);
        }

        if (!m_archive.summary.methods.empty() && height - y > px(160))
        {
            std::string methods;
            for (size_t i = 0; i < m_archive.summary.methods.size(); ++i)
            {
                const MethodCount& method = m_archive.summary.methods[i];
                if (i)
                    methods += "    ";
                methods += fmt::format("{} {} blocks  {}", method.name, method.blocks, formatBytes(method.compressed));
            }
            ui.caption({ px(20), y - px(8), width - px(40), px(20) }, methods, c.white, 12);
            y += px(20);
        }

        ui.label(px(20), y, "Contents", c.muted, 11);
        y += px(16);

        const int row_h = px(22);
        Rect list { px(16), y, width - px(32), height - y - px(64) };
        if (list.h > 0)
            ui.canvas.draw(list, c.panel);
        const int visible = std::max(1, list.h / row_h);
        const int total = int(m_archive.entries.size());
        m_list_offset = std::clamp(m_list_offset, 0.0, double(std::max(0, total - visible)));
        const int first = int(m_list_offset);

        for (int i = 0; i < visible && first + i < total; ++i)
        {
            const ArchiveEntry& entry = m_archive.entries[size_t(first + i)];
            Rect row { list.x + px(8), list.y + i * row_h, list.w - px(20), row_h };
            if (row.y + row.h < list.y || row.y >= list.y + list.h)
                continue;
            if (ui.hot(row))
                ui.canvas.draw(row, c.hover);

            iris::Color name_color = entry.folder ? c.lavender : c.white;
            if (entry.verify == VerifyMark::Pass)
                name_color = c.mint;
            else if (entry.verify == VerifyMark::Fail)
                name_color = fail;

            ui.caption({ row.x, row.y, row.w - px(280), row.h }, entry.name, name_color, 12);
            if (!entry.folder)
            {
                ui.label(row.x + row.w - px(268), row.y + row.h / 2, formatBytes(entry.size), c.muted, 11);
                const std::string storage = entry.segments > 1 ? "split" : (entry.stored ? "store" : methodLabel(entry.method));
                ui.label(row.x + row.w - px(176), row.y + row.h / 2, storage, c.muted, 11);
                if (entry.verify == VerifyMark::Pass)
                    ui.label(row.x + row.w - px(52), row.y + row.h / 2, "PASS", c.mint, 11, true);
                else if (entry.verify == VerifyMark::Fail)
                    ui.label(row.x + row.w - px(52), row.y + row.h / 2,
                        fmt::format("FAIL {:08x}", entry.actual_checksum), fail, 11, true);
                else
                    ui.label(row.x + row.w - px(52), row.y + row.h / 2,
                        entry.checksum ? fmt::format("{:08x}", entry.checksum) : "—", c.quiet, 11, true);
            }
        }

        if (list.h >= row_h)
            ui.scrollbar(m_list_bar, { list.x + list.w - px(8), list.y, px(6), list.h },
                         m_list_offset, visible, std::max(0, total - visible));
        else
            m_list_bar = {};

        m_extract_btn = { px(20), height - px(48), px(140), px(32) };
        m_verify_btn = { px(170), height - px(48), px(150), px(32) };
        m_close_btn = { px(330), height - px(48), px(100), px(32) };
        if (width > px(550))
            ui.caption({px(448), height - px(48), width - px(464), px(32)}, "To  " + m_output, c.muted, 12);
        ui.button(m_extract_btn, "Decompress", true, true, 13);
        ui.button(m_verify_btn, "Verify archive", false, true, 13);
        ui.button(m_close_btn, "Close", false, true, 13);
    }

    void App::drawScanning(iris::Widgets& ui, int width, int height)
    {
        const auto& c = ui.colors;
        auto px = [&](int n) { return ui.px(n); };
        drawHeader(ui, width, m_scan_is_archive ? "DECOMPRESS" : "COMPRESS", m_scan_label);

        const u64 current = m_scan_current.load();
        const u64 total = m_scan_total.load();
        const float fraction = total ? float(current) / float(total) : 0.0f;

        ui.label(width / 2, height / 2 - px(28), m_scan_label, c.white, 18, true);
        drawBar(ui, { px(80), height / 2, width - px(160), px(22) }, fraction, c.yellow);
        if (total)
            ui.label(width / 2, height / 2 + px(36), fmt::format("{} / {}", current, total), c.muted, 13, true);
        else
            ui.label(width / 2, height / 2 + px(36), fmt::format("{} files", current), c.muted, 13, true);
    }
}
