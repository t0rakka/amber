/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#include "app.hpp"
#include "theme.hpp"
#include "engine/formats.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <mango/core/string.hpp>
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

        std::string defaultArchivePath(const std::vector<std::string>& inputs, OutputFormat format)
        {
            const std::string ext = format == OutputFormat::Zip ? ".zip" : format == OutputFormat::SevenZip ? ".7z" : ".hbs";
            if (inputs.empty())
                return "result" + ext;

            std::filesystem::path first(stripSlash(inputs.front()));
            std::error_code error;
            if (std::filesystem::is_directory(first, error))
            {
                auto parent = first.parent_path();
                auto name = first.filename().string();
                if (name.empty() || name == ".")
                    name = "archive";
                return (parent / (name + ext)).string();
            }

            auto parent = first.parent_path();
            if (inputs.size() == 1)
                return (parent / (first.stem().string() + ext)).string();
            return (parent / ("result" + ext)).string();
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
    }

    void App::selectFormat(OutputFormat format)
    {
        m_options = m_savedOptions[int(format)];
        m_methods.clear();
        m_method_btns.clear();
        for (const Compressor& codec : getCompressors())
        {
            if (supportsCodec(format, codec.name))
                m_methods.push_back(codec.name);
        }
        if (std::find(m_methods.begin(), m_methods.end(), m_options.method) == m_methods.end())
            m_options = applyIntent(Intent::StoreOnly, m_options);
        m_output = availablePath(defaultArchivePath(m_inputs, format), true);
    }

    App::~App()
    {
        m_job.cancel();
        if (m_scan_thread.joinable())
            m_scan_thread.join();
    }

    void App::startup(std::string_view initial_path)
    {
        m_sound.toggle(false);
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
        m_map_cells.clear();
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

    void App::startArchiveScan(std::string path, ScanTarget target)
    {
        if (m_scan_thread.joinable())
            m_scan_thread.join();

        m_scan_target = target;
        m_scan_label = "Scanning archive";
        m_scan_error.clear();
        m_scan_current = 0;
        m_scan_total = 0;
        m_scan_running = true;
        m_mode = Mode::Decompress;
        m_screen = Screen::Scanning;
        m_sound.update(audio::Cue::Scan, 0, .15f);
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
        for (int i = 0; i < 3; ++i)
        {
            m_savedOptions[i] = m_options;
            m_savedOptions[i].format = OutputFormat(i);
            m_savedOptions[i] = applyIntent(Intent::Balanced, m_savedOptions[i]);
        }
        selectFormat(OutputFormat::Hbs);
        m_scan_target = ScanTarget::Compress;
        m_scan_label = "Scanning files";
        m_scan_error.clear();
        m_scan_current = 0;
        m_scan_total = 0;
        m_scan_running = true;
        m_mode = Mode::Compress;
        m_screen = Screen::Scanning;
        m_sound.update(audio::Cue::Scan, 0, .15f);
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

        if (m_scan_target != ScanTarget::Compress)
        {
            m_archive = std::move(m_scan_archive);
            m_output = availablePath(defaultExtractPath(m_archive.path), false);
            m_list_offset = 0;
            m_mode = Mode::Decompress;
            m_screen = Screen::Decompress;
            if (m_scan_target == ScanTarget::FastVerify || m_scan_target == ScanTarget::FullVerify)
                beginVerify(m_scan_target == ScanTarget::FastVerify);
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
        m_output = availablePath(defaultArchivePath(m_inputs, m_options.format), true);
        m_list_offset = 0;
        m_list_bar = {};
        m_review_columns = 0;
        m_review_lines.clear();
        m_accept_btn = {};
        m_job.startCompress(m_inputs, m_output, m_options);
        m_job_kind = JobKind::Compress;
        m_mode = Mode::Compress;
        m_result = {};
        m_meter = {};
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
        m_meter = {};
        m_screen = Screen::Working;
        requestRedraw();
    }

    void App::beginVerify(bool fast)
    {
        if (m_archive.path.empty())
            return;
        if (fast && !m_archive.can_fast_verify)
            return;
        m_fast_verify = fast;
        m_job.startVerify(m_archive.path, fast);
        m_job_kind = JobKind::Verify;
        m_mode = Mode::Decompress;
        m_result = {};
        m_meter = {};
        m_screen = Screen::Working;
        requestRedraw();
    }

    void App::settleJob()
    {
        if (m_screen != Screen::Working || m_job.running())
            return;

        m_result = m_job.progress().takeResult();
        if (m_result.phase == Phase::Failed)
            fmt::print(stderr, "Amber: {}\n", m_result.message);
        if (m_job_kind != JobKind::Compress)
        {
            applyVerifyReport(m_archive, m_result.verify);
            m_map_cells.clear();
            m_result.verify.files = std::vector<VerifyFileResult>();
        }
        m_meter.finishedAt = mango::Time::ms();
        m_meter.finalNeedle = m_meter.needle;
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
        if (m_volumeDrag)
        {
            m_sound.setVolume(float(x - m_volume.x) / std::max(1, m_volume.w));
            requestRedraw();
            return;
        }
        if (m_list_bar.held)
        {
            m_list_bar.input(iris::Scrollbar::Event::Move, x, y);
            m_list_offset = m_list_bar.offset;
        }
        requestRedraw();
    }

    void App::onMouseClick(int x, int y, MouseButton button, int count)
    {
        m_mouse_x = x;
        m_mouse_y = y;

        if (!m_list_bar.held && soundInput(button, count))
        {
            requestRedraw();
            return;
        }
        const bool reviewing = m_screen == Screen::Working && m_result.changes;
        if (button == MOUSEBUTTON_WHEEL && (m_screen == Screen::Decompress || reviewing))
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
            if (m_screen == Screen::Idle && m_themeButton.contains(x, y))
            {
                cycleTheme();
                requestRedraw();
                return;
            }
            if ((m_screen == Screen::Decompress || reviewing) && m_list_bar.input(iris::Scrollbar::Event::Press, x, y))
            {
                m_list_offset = m_list_bar.offset;
                requestRedraw();
                return;
            }

            if (m_screen == Screen::CompressDialog)
            {
                for (int i = 0; i < 3; ++i)
                {
                    if (m_format_btns[i].contains(x, y))
                    {
                        m_savedOptions[int(m_options.format)] = m_options;
                        m_savedOptions[i].verify_write = m_options.verify_write;
                        selectFormat(OutputFormat(i));
                        requestRedraw();
                        return;
                    }
                }
                for (size_t i = 0; i < m_intent_btns.size(); ++i)
                {
                    if (m_intent_btns[i].contains(x, y))
                    {
                        auto preset = applyIntent(Intent(i), m_options);
                        if (std::find(m_methods.begin(), m_methods.end(), preset.method) == m_methods.end())
                            return;
                        m_options = preset;
                        requestRedraw();
                        return;
                    }
                }
                for (size_t i = 0; i < m_method_btns.size(); ++i)
                {
                    if (m_method_btns[i].contains(x, y))
                    {
                        m_options.method = m_methods[i];
                        if (m_options.method == "none")
                            m_options = applyIntent(Intent::StoreOnly, m_options);
                        else if (!m_options.store_threshold)
                        {
                            const auto method = m_options.method;
                            m_options = applyIntent(Intent::Balanced, m_options);
                            m_options.method = method;
                        }
                        m_options.level = m_options.levels().balanced;
                        requestRedraw();
                        return;
                    }
                }
                if (m_options.store_threshold && m_level_minus.contains(x, y))
                {
                    m_options.level = std::max(m_options.minLevel(), m_options.level - 1);
                    requestRedraw();
                    return;
                }
                if (m_options.store_threshold && m_level_plus.contains(x, y))
                {
                    m_options.level = std::min(m_options.maxLevel(), m_options.level + 1);
                    requestRedraw();
                    return;
                }
                if (!m_options.storesOnly() && m_store_toggle.contains(x, y))
                {
                    m_options.keep_raw = !m_options.keep_raw;
                    requestRedraw();
                    return;
                }
                if (m_options.supportsSingleFileMode() && m_one_file.contains(x, y))
                {
                    m_options.one_file = !m_options.one_file;
                    requestRedraw();
                    return;
                }
                if (m_verify_write.contains(x, y))
                {
                    m_options.verify_write = !m_options.verify_write;
                    requestRedraw();
                    return;
                }
                if (m_options.keep_raw && !m_options.storesOnly() &&
                    (m_threshold_minus.contains(x, y) || m_threshold_plus.contains(x, y)))
                {
                    const int delta = m_threshold_plus.contains(x, y) ? 1 : -1;
                    m_options.store_threshold = std::clamp(int(m_options.store_threshold) + delta, 1, 100);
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
                if (reviewing && m_accept_btn.contains(x, y))
                {
                    m_job.progress().acceptChanges();
                    return;
                }
                if (m_cancel_btn.contains(x, y) && m_job.running())
                {
                    m_job.cancel();
                    requestRedraw();
                    return;
                }
            }
            else if (m_screen == Screen::Report)
            {
                if (m_close_btn.contains(x, y))
                {
                    dismissReport();
                    return;
                }
                if (m_job_kind == JobKind::Compress && m_result.phase == Phase::Done)
                {
                    const bool fast = isHbsPath(m_result.archive) && m_fast_btn.contains(x, y);
                    if (fast || m_verify_btn.contains(x, y))
                    {
                        // Load the published archive so per-file results are available after verification.
                        startArchiveScan(m_result.archive, fast ? ScanTarget::FastVerify : ScanTarget::FullVerify);
                        return;
                    }
                }
            }
            else if (m_screen == Screen::Decompress)
            {
                if (m_extract_btn.contains(x, y))
                {
                    beginExtract();
                    return;
                }
                if (m_archive.can_fast_verify && m_fast_btn.contains(x, y))
                {
                    beginVerify(true);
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
        if (code == KEYCODE_M)
            m_soundKey = false;
        if (m_actionKey == code)
            m_actionKey = KEYCODE_NONE;
    }

    void App::onKeyPress(Keycode code, u32 mask)
    {
        MANGO_UNREFERENCED(mask);
        if (code == KEYCODE_M && !mask && theme::current.profile != "silent")
        {
            if (!m_soundKey)
            {
                m_soundKey = true;
                m_volumeDrag = false;
                m_sound.toggle();
                requestRedraw();
            }
            return;
        }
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
        if (m_screen == Screen::Scanning || m_screen == Screen::Working ||
            (m_screen == Screen::Report && mango::Time::ms() - m_meter.finishedAt < 600))
            m_window.requestFrameIn(1.0 / 60.0);
        else if (m_screen == Screen::CompressDialog ||
                 (m_screen == Screen::Idle && theme::current.art.empty()))
            m_window.requestFrameIn(1.0 / 24.0);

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

        if (m_screen == Screen::Working)
            m_result = m_job.snapshot();
        updateInstruments();
        updateSound();
        if (!m_renderer.beginFrame(m_instruments))
            return;

        m_renderer.endFrame(m_mouse_x, m_mouse_y, [&](iris::Widgets& ui, VkExtent2D extent)
        {
            draw(ui, extent);
        });
    }

    void App::drawBar(iris::Widgets& ui, Rect r, float fraction, iris::Color fill)
    {
        fraction = std::clamp(fraction, 0.0f, 1.0f);
        ui.canvas.draw(r, ui.colors.idle);
        const int w = int(std::round((r.w - 2) * fraction));
        if (w > 0)
            ui.canvas.draw({ r.x + 1, r.y + 1, w, std::max(1, r.h - 2) }, fill);
    }

    iris::Color App::blockColor(const iris::Palette& colors, BlockState state) const
    {
        switch (state)
        {
            case BlockState::Pending: return colors.idle;
            case BlockState::Reading: return colors.lavender;
            case BlockState::Compressing: return colors.yellow;
            case BlockState::Writing: return theme::current.fill;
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
            case Screen::Working:
                if (m_result.changes)
                    drawChanges(ui, width, height);
                else
                    drawWorking(ui, width, height, m_result);
                break;
            case Screen::Decompress: drawDecompress(ui, width, height); break;
        }
        drawSound(ui, width);
    }

    void App::cycleTheme()
    {
        try
        {
            const auto ids = theme::discover();
            if (ids.empty())
                MANGO_EXCEPTION("No installed themes");
            // Advance even after a broken theme so later entries remain reachable.
            auto next = std::upper_bound(ids.begin(), ids.end(),
                m_themeCursor.empty() ? theme::current.id : m_themeCursor);
            m_themeCursor = next == ids.end() ? ids.front() : *next;
            auto style = theme::load(m_themeCursor);
            m_renderer.switchTheme(style);
            theme::current = std::move(style);
            m_sound.reload();
            m_status.clear();
        }
        catch (const std::exception& e)
        {
            m_status = e.what();
            printLine(Print::Warning, "{}", m_status);
        }
    }

    void App::drawIdle(iris::Widgets& ui, int width, int height)
    {
        const auto& c = ui.colors;
        auto px = [&](int n) { return ui.px(n); };
        if (!theme::current.art.empty())
        {
            // Fill a typical window with the 3:2 photograph. Limit cropping
            // on ultrawide and portrait displays to keep the cubes in view.
            ui.canvas.draw({0, 0, width, height}, iris::Color(0.002f, 0.002f, 0.003f, 1));
            const int artWidth = std::min(std::max(width, height * 3 / 2), std::min(width * 5 / 4, height * 9 / 5));
            const int artHeight = artWidth * 2 / 3;
            ui.canvas.icon({(width - artWidth) / 2, (height - artHeight) / 2, artWidth, artHeight}, 0);
        }

        m_themeButton = {px(16), px(16), std::min(px(196), width - px(32)), px(32)};
        theme::button(ui, m_themeButton, "THEME    /    " + theme::current.name, false);

        const int w = std::min(px(480), width - px(24));
        const int h = px((theme::current.profile == "silent" ? 88 : 126) + (m_status.empty() ? 0 : 28));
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

        // Keep the right-hand instrument visible on wide screens.
        const bool wide = width >= px(900) && height >= px(570);
        if (wide)
            width = int(width * .594f);
        const int space = std::clamp((height - px(616))/5, 0, px(36));
        const char* formats[] = { "HBS", "ZIP", "7z" };
        const int strideFormat = std::min(px(108), (width - px(146)) / 3);
        int y = px(78) + space;
        for (int i = 0; i < 3; ++i)
        {
            auto& box = m_format_btns[i];
            box = { width - px(18) - (3 - i) * strideFormat, y - px(16), strideFormat - px(6), px(30) };
            theme::button(ui, box, formats[i], false, true, 13);
            const int inset = std::max(1, px(1));
            const int x = box.x + px(6);
            const int top = box.y + (box.h - px(10)) / 2;
            ui.canvas.draw({x, top, px(10), px(10)}, c.ink);
            if (i == int(m_options.format))
                ui.canvas.draw({x + inset, top + inset, px(10) - 2*inset, px(10) - 2*inset},
                               iris::Color(.12f, .94f, .28f, 1));
        }
        ui.label(px(24), y, "01    /    SOURCE", theme::current.secondary, 12);
        y += px(22);
        const size_t show = std::min(m_inputs.size(), size_t(std::clamp((height - px(520)) / px(20), 1, 4)));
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
        ui.label(px(24), y, fmt::format("{}    /    {} files", formatBytes(m_scan.bytes), m_scan.files), c.white, 20);
        y += px(22);
        ui.caption({ px(24), y, width - px(48), px(20) }, "Output  " + m_output, c.muted, 12);
        y += px(36);

        y += space;
        ui.label(px(24), y, "02    /    PRESET", theme::current.secondary, 12);
        y += px(22);
        const auto preset = applyIntent(m_options.intent, m_options);
        const bool custom = preset.method != m_options.method || preset.level != m_options.level ||
                            preset.store_threshold != m_options.store_threshold || !m_options.keep_raw;
        constexpr int count = int(Intent::StoreOnly) + 1;
        m_intent_btns.assign(count, {});
        const int intent_w = (width - px(48) - (count - 1) * px(6)) / count;
        for (int i = 0; i < count; ++i)
        {
            m_intent_btns[size_t(i)] = { px(24) + i * (intent_w + px(6)), y, intent_w, px(32) };
            const auto candidate = applyIntent(Intent(i), m_options);
            bool available = std::find(m_methods.begin(), m_methods.end(), candidate.method) != m_methods.end();
            const auto label = intentName(Intent(i));
            theme::button(ui, m_intent_btns[size_t(i)], label, !custom && int(m_options.intent) == i, available, intent_w < px(90) ? 10 : 12);
        }
        y += px(50);
        const char* hint = custom ? "Custom settings" : intentHint(m_options.intent);
        if (m_options.format == OutputFormat::Zip)
            hint = m_options.method == "zlib" ? "zlib encoder   /   Standard ZIP Deflate" : "Compatible ZIP   /   Deflate or Store";
        if (m_options.format == OutputFormat::SevenZip)
            hint = m_options.method == "zstd" ? "Requires a 7z reader with Zstandard support" : "Non-solid 7z   /   One stream per file";
        const auto levels = m_options.levels();
        if (m_options.storesOnly())
            hint = "Store without compression";
        const auto range = levels.minimum == levels.maximum ? fmt::format("Fixed level {}", levels.minimum) :
            fmt::format("Levels {}–{}", levels.minimum, levels.maximum);
        ui.caption({ px(24), y - px(10), width - px(48), px(20) }, fmt::format("{}    /    {}", range, hint), c.muted, 12);
        y += px(28);

        y += space;
        ui.label(px(24), y, "03    /    CODEC", theme::current.secondary, 12);
        y += px(22);
        m_method_btns.assign(m_methods.size(), {});
        const int columns = std::max(1, std::min(int(m_methods.size()), wide ? 6 : (width-px(48))/px(72)));
        const int stride = (width-px(42)) / columns;
        for (size_t i = 0; i < m_methods.size(); ++i)
        {
            m_method_btns[i] = {px(24) + int(i%columns)*stride, y + int(i/columns)*px(36), stride-px(6), px(30)};
            const auto label = m_options.format != OutputFormat::Hbs && m_methods[i] == "none" ?
                (m_options.format == OutputFormat::Zip ? "Store" : "Copy") : m_methods[i];
            theme::button(ui, m_method_btns[i], label, m_methods[i] == m_options.method, true, 12);
        }
        y += int((m_methods.size()+columns-1)/columns)*px(36)+px(12);

        ui.label(px(24), y + px(12), "Level", c.muted, 12);
        m_level_minus = { px(80), y, px(32), px(28) };
        m_level_plus = { px(160), y, px(32), px(28) };
        theme::button(ui, m_level_minus, "−", false, m_options.store_threshold && m_options.level > levels.minimum, 14);
        ui.label(px(128), y + px(14), fmt::format("{}", m_options.level), c.white, 14, true);
        theme::button(ui, m_level_plus, "+", false, m_options.store_threshold && m_options.level < levels.maximum, 14);

        const bool codec = !m_options.storesOnly();
        const bool threshold = codec && m_options.keep_raw;
        ui.label(px(216), y + px(12), "Raw above", threshold ? c.muted : c.quiet, 12);
        m_threshold_minus = { px(294), y, px(32), px(28) };
        m_threshold_plus = { px(386), y, px(32), px(28) };
        theme::button(ui, m_threshold_minus, "−", false, threshold && m_options.store_threshold > 1, 14);
        theme::button(ui, m_threshold_plus, "+", false, threshold && m_options.store_threshold < 100, 14);
        ui.label(px(356), y + px(14), threshold ? fmt::format("{}%", m_options.store_threshold) : "—",
                 threshold ? c.white : c.quiet, 14, true);

        y += px(36);
        const int half = (width - px(56)) / 2;
        m_store_toggle = {px(24), y, half, px(30)};
        m_verify_write = {px(32) + half, y, half, px(30)};
        theme::checkbox(ui, m_store_toggle, "Store incompressible raw", m_options.keep_raw, codec);
        theme::checkbox(ui, m_verify_write, "Verify after compression", m_options.verify_write);

        m_one_file = {};
        if (m_options.supportsSingleFileMode())
        {
            m_one_file = {px(332), height - px(61), width - px(344), px(30)};
            theme::checkbox(ui, m_one_file, width < px(500) ? "Serial" : "One file at a time", m_options.one_file);
        }
        m_compress_btn = { px(24), height - px(64), px(160), px(36) };
        m_cancel_btn = { px(196), height - px(64), px(120), px(36) };
        theme::button(ui, m_compress_btn, "Compress", true, true, 14);
        theme::button(ui, m_cancel_btn, "Cancel", false, true, 14);

    }

    void App::drawChanges(iris::Widgets& ui, int width, int height)
    {
        const auto& c = ui.colors;
        auto px = [&](int n) { return ui.px(n); };
        const auto& changes = *m_result.changes;
        drawHeader(ui, width, "SOURCE REVIEW", m_output);
        const int x = px(20);
        const int w = width - 2 * x;
        ui.caption({x, px(52), w, px(36)}, fmt::format("Source changes detected    /    {}", changes.size()), c.yellow, 21);
        ui.caption({x, px(90), w, px(22)}, "Accept keeps the bytes already read. Files may contain mixed revisions.", c.white, 13);
        ui.caption({x, px(112), w, px(22)}, "Cancel discards the partial archive.", c.muted, 13);

        const size_t columns = std::max(1, (w - px(36)) / std::max(1, px(13)));
        if (columns != m_review_columns)
        {
            m_review_columns = columns;
            m_review_lines.clear();
            auto append = [&](const std::string& value, bool reason)
            {
                const auto text = utf32_from_utf8(value);
                const size_t width = reason && columns > 2 ? columns - 2 : columns;
                for (size_t i = 0; i < text.size(); i += width)
                    m_review_lines.push_back({utf8_from_utf32(text.substr(i, width)), reason});
            };
            for (const auto& change : changes)
            {
                append(change.filename, false);
                append(change.reason, true);
            }
        }
        const int y = px(144);
        const int h = px(22);
        const int visible = std::max(0, (height - y - px(64)) / h);
        const int total = int(m_review_lines.size());
        const int limit = std::max(0, total - visible);
        m_list_offset = std::clamp(m_list_offset, 0.0, double(limit));
        const int first = int(m_list_offset);
        for (int i = 0; i < visible && first + i < total; ++i)
        {
            ui.canvas.draw({x, y + i*h, w, h}, c.panel);
            const auto& line = m_review_lines[first+i];
            ui.label(x + px(line.reason ? 24 : 8), y + i*h + px(3), line.text,
                     line.reason ? c.yellow : c.white, line.reason ? 12 : 13);
        }
        ui.scrollbar(m_list_bar, {x + w - px(8), y, px(6), visible*h}, m_list_offset, visible, limit);
        m_accept_btn = {x, height - px(48), px(156), px(32)};
        m_cancel_btn = {x + px(168), height - px(48), px(110), px(32)};
        theme::button(ui, m_accept_btn, "Accept changes", true, true, 14);
        theme::button(ui, m_cancel_btn, "Cancel", false, true, 14);
    }

    void App::drawReport(iris::Widgets& ui, int width, int height)
    {
        const auto& c = ui.colors;
        auto px = [&](int n) { return ui.px(n); };
        const auto& r = m_result;
        const bool compress = m_job_kind == JobKind::Compress;
        const bool extract = m_job_kind == JobKind::Extract;
        const bool success = r.phase == Phase::Done;
        const bool fast = m_job_kind == JobKind::Verify && m_fast_verify;
        const char* action = compress ? "Compression" : extract ? "Extraction" :
                             fast ? "Fast verification" : m_archive.can_fast_verify ? "Full verification" : "Verification";
        const bool unavailable = !compress && !extract && !fast && !r.verify.checked;
        const char* outcome = !success ? (r.phase == Phase::Cancelled ? "cancelled" : "failed") :
            unavailable ? "unavailable" : "complete";
        drawHeader(ui, width, "REPORT", r.archive);
        drawInstrument(ui);
        const int left = m_instruments.radius > 0 ? int(width * .48f) : px(20);
        const int w = width - left - px(20);
        // Theme mint can be blue or pink. Keep successful checks consistently green.
        const iris::Color green { .42f, 1.f, .52f, 1.f };
        const bool passed = m_job_kind == JobKind::Verify && success && !unavailable &&
                            r.verify.ran && r.verify.passed;
        const auto accent = !success || unavailable ? c.yellow : c.mint;
        const int top = std::max(px(58), (height - px(416))/2);
        ui.caption({left, top, w, px(36)}, fmt::format("{} {}", action, passed ? "PASSED" : outcome),
                   passed ? green : accent, 23);
        int y = top + px(46);
        auto row = [&](const char* name, const std::string& value, bool highlight = false,
                       const std::string& detail = {})
        {
            const int h = std::clamp((height - top - px(110))/(compress ? 13 : 10), px(20), px(36));
            if (y + h > height - px(60))
                return;
            ui.canvas.draw({left, y, w, h - 1}, c.panel);
            ui.caption({left + px(10), y, px(114), h}, name, c.muted, 12);
            iris::Rect cell {left + px(130), y, w - px(140), h};
            if (!detail.empty())
            {
                const int offset = px(148);
                ui.caption({cell.x + offset, y, cell.w - offset, h}, detail, c.white, 13);
                cell.w = std::min(cell.w, offset - px(8));
            }
            ui.caption(cell, value, highlight ? green : c.white, 13);
            y += h;
        };

        if (r.phase == Phase::Failed)
        {
            // Keep paths readable even when a single filename exceeds the panel width.
            const auto message = utf32_from_utf8(r.message);
            const size_t columns = std::max(1, (w - px(20)) / std::max(1, px(13)));
            const int h = px(21);
            for (size_t start = 0; start < message.size() && y + h <= height - px(60); )
            {
                size_t end = std::min(start + columns, message.size());
                if (end < message.size())
                {
                    const auto split = message.find_last_of(U" /\\", end - 1);
                    if (split != std::u32string::npos && split >= start)
                        end = split + 1;
                }
                ui.canvas.draw({left, y, w, h}, c.panel);
                ui.label(left + px(10), y + px(3), utf8_from_utf32(message.substr(start, end - start)), c.white, 13);
                start = end;
                y += h;
            }
        }
        else if (!success || unavailable)
            row("Status", r.message);
        if (success && r.readback_started)
            row("Readback", "CRC32C PASSED", true, fmt::format("{}    {}", formatBytes(r.readback_done), formatDuration(r.readback_ms)));
        if (success && r.accepted_changes)
            row("Accepted", fmt::format("{} source changes", r.accepted_changes));
        if (extract || compress)
            row("Destination", m_output);
        if (r.verify.fast)
        {
            row("Index CRC32C", "PASSED", true);
            row("Payload CRC32C", r.verify.payload_match ? "PASSED" : "Failed", r.verify.payload_match);
            row("Block CRC32C", fmt::format("{} PASSED", r.verify.checked - r.verify.errors),
                r.verify.checked > r.verify.errors, fmt::format("{} failed", r.verify.errors));
            row("File contents", "Use Full verify to check decoded files");
        }
        else if (r.verify.ran)
            row("Checksums", fmt::format("{} PASSED", r.verify.checked - r.verify.errors),
                r.verify.checked > r.verify.errors, fmt::format("{} failed    {} skipped", r.verify.errors, r.verify.skipped));
        if (!fast)
            row("Contents", fmt::format("{} files    {} folders    {}", r.files, r.folders, formatBytes(r.bytes_in)));
        row("Processed", formatBytes(r.bytes_done));
        row("Elapsed", formatDuration(r.elapsed_ms));
        row("Average", r.elapsed_ms ? speedText(r.bytes_done * 1000.0 / (1048576 * double(r.elapsed_ms))) : "—");
        if (compress)
        {
            if (success)
            {
                row("Archive", formatBytes(r.bytes_out));
                if (r.bytes_in)
                    row("Size ratio", fmt::format("{:.1f}% of original", 100.0 * r.bytes_out / r.bytes_in));
            }
            row("Method", r.method == "none" ? "Store only" :
                fmt::format("{}    level {}", r.method, r.level));
            row("Timing", fmt::format("Scan  {}    Write  {}", formatDuration(r.scan_ms), formatDuration(r.compress_ms)));
        }
        if (m_meter.peak > 0)
            row("Peak", speedText(m_meter.peak));
        if (r.blocks_total && !fast)
            row("Blocks", fmt::format("{} / {}", r.blocks_done, r.blocks_total));
        m_close_btn = {width - px(170), height - px(48), px(150), px(32)};
        if (compress && success)
        {
            const bool hbs = isHbsPath(r.archive);
            const int stride = std::min(px(158), (width - px(40) + px(8)) / (hbs ? 3 : 2));
            auto button = [&](int slot)
            {
                return iris::Rect {width - px(20) + px(8) - slot * stride, height - px(48), stride - px(8), px(32)};
            };
            m_close_btn = button(1);
            m_verify_btn = button(2);
            m_fast_btn = hbs ? button(3) : iris::Rect {};
            if (hbs)
                theme::button(ui, m_fast_btn, "Fast verify", false, true, 13);
            theme::button(ui, m_verify_btn, hbs ? "Full verify" : "Verify archive", false, true, 13);
        }
        theme::button(ui, m_close_btn, compress ? "Done" : "Back to archive", true, true, 13);
    }

    void App::drawHeader(iris::Widgets& ui, int width, const char* mode, const std::string& detail)
    {
        const auto& c = ui.colors;
        auto px = [&](int n) { return ui.px(n); };
        ui.canvas.draw({0,0,width,px(48)}, c.panel);
        ui.canvas.draw({0,px(47),width,1}, iris::Color(.09f,.32f,.48f,.65f));
        for (int i=0; i<3; ++i)
            ui.canvas.draw({px(14+i*5),px(16+i*3),px(3),px(17-i*3)},c.yellow);
        ui.label(px(38), px(24), "AMBER", c.yellow, 16);
        ui.label(px(116), px(24), mode, theme::current.secondary, 12);
        ui.caption({ px(228), px(12), width - px(460), px(24) }, detail, c.muted, 12);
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
        theme::glass(ui, {px(16), y, width - px(32), stats_h}, theme::current.secondary);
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
            const bool checked = verification.fast || verification.checked != 0;
            ui.canvas.draw(banner, !checked ? c.idle : verification.passed ? c.mint : fail);
            ui.caption({px(28), y, width - px(56), px(32)},
                verification.fast ? (verification.passed ?
                    fmt::format("Fast verify    {} blocks passed    /    Stored bytes intact", verification.checked) :
                    fmt::format("Fast verify failed    {} damaged blocks    {} files at risk", verification.errors, verification.affected)) :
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
            enum : uint8_t { Empty, Stored, Idle, Small, Medium, Large, Damaged };
            const iris::Color palette[] = { c.lavender, c.quiet, c.idle, c.mint, c.yellow, theme::current.fill, fail };
            if (m_map_cells.size() != size_t(cells))
            {
                m_map_cells.resize(cells);
                const auto& bad = verification.damaged_blocks;
                for (int cell = 0; cell < cells; ++cell)
                {
                    const size_t begin = size_t(int64_t(cell) * count / cells);
                    const size_t end = size_t(int64_t(cell + 1) * count / cells);
                    const auto hit = std::lower_bound(bad.begin(), bad.end(), begin);
                    if (hit != bad.end() && *hit < end)
                    {
                        m_map_cells[cell] = Damaged;
                        continue;
                    }
                    const auto* block = &m_archive.blocks_info[begin];
                    for (size_t i = begin + 1; i < end; ++i)
                    {
                        const auto& candidate = m_archive.blocks_info[i];
                        if (candidate.uncompressed && candidate.compressed > candidate.uncompressed / 2)
                            block = &candidate;
                    }
                    if (!block->uncompressed && !block->compressed)
                        m_map_cells[cell] = Empty;
                    else if (block->method == Compressor::NONE)
                        m_map_cells[cell] = Stored;
                    else if (!block->uncompressed)
                        m_map_cells[cell] = Idle;
                    else
                    {
                        const float ratio = float(block->compressed) / float(block->uncompressed);
                        m_map_cells[cell] = ratio < .5f ? Small : ratio < .9f ? Medium : Large;
                    }
                }
            }
            ui.canvas.strip({map.x, map.y + 2, map.w, map.h - 4}, m_map_cells, palette, 1);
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

            ui.caption({ row.x, row.y, row.w - px(340), row.h }, entry.name, name_color, 12);
            if (!entry.folder)
            {
                ui.label(row.x + row.w - px(330), row.y + row.h / 2, formatBytes(entry.size), c.muted, 11);
                const auto ratio = entry.packedPercent >= 0 ?
                    fmt::format("{}{:.1f}%", entry.estimated ? "~" : "", entry.packedPercent) : "—";
                ui.label(row.x + row.w - px(224), row.y + row.h / 2, ratio, c.muted, 11, true);
                const std::string storage = entry.segments > 1 ? "split" : (entry.stored ? "store" : entry.method ? methodLabel(entry.method) : "—");
                ui.label(row.x + row.w - px(176), row.y + row.h / 2, storage, c.muted, 11);
                if (entry.verify == VerifyMark::Pass)
                    ui.label(row.x + row.w - px(52), row.y + row.h / 2, "PASS", c.mint, 11, true);
                else if (entry.verify == VerifyMark::Fail)
                    ui.label(row.x + row.w - px(52), row.y + row.h / 2,
                        verification.fast ? "AT RISK" : fmt::format("FAIL {:08x}", entry.actual_checksum), fail, 11, true);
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

        const bool fast = m_archive.can_fast_verify;
        const int stride = std::min(px(138), (width - px(40)) / (fast ? 4 : 3));
        auto action = [&](int slot) { return Rect { px(20) + slot*stride, height - px(48), stride-px(8), px(32) }; };
        m_extract_btn = action(0);
        m_fast_btn = fast ? action(1) : Rect {};
        m_verify_btn = action(fast ? 2 : 1);
        m_close_btn = action(fast ? 3 : 2);
        const int detail = m_close_btn.x + m_close_btn.w + px(12);
        if (width > detail + px(90))
        {
            std::string hint = "To  " + m_output;
            if (fast && ui.hot(m_fast_btn))
                hint = "Check stored bytes without decoding files";
            else if (fast && ui.hot(m_verify_btn))
                hint = "Decode and check file contents";
            ui.caption({detail, height - px(48), width - detail - px(16), px(32)}, hint, c.muted, 12);
        }
        theme::button(ui, m_extract_btn, "Decompress", true, true, 13);
        if (fast)
            theme::button(ui, m_fast_btn, "Fast verify", false, true, 13);
        theme::button(ui, m_verify_btn, fast ? "Full verify" : "Verify archive", false, true, 13);
        theme::button(ui, m_close_btn, "Close", false, true, 13);
    }

    void App::drawScanning(iris::Widgets& ui, int width, int height)
    {
        const auto& c = ui.colors;
        auto px = [&](int n) { return ui.px(n); };
        drawHeader(ui, width, m_scan_target == ScanTarget::Compress ? "COMPRESS" : "DECOMPRESS", m_scan_label);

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
