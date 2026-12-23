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
            if (std::filesystem::is_regular_file(cleaned, error) || std::filesystem::exists(cleaned, error))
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
            m_scan_running = false;
        });
        requestRedraw();
    }

    void App::startInputScan(std::vector<std::string> inputs)
    {
        if (m_scan_thread.joinable())
            m_scan_thread.join();

        m_inputs = std::move(inputs);
        m_output = defaultArchivePath(m_inputs);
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
            m_verify = {};
            m_list_offset = 0;
            m_mode = Mode::Decompress;
            m_screen = Screen::Decompress;
            m_status = fmt::format("{} files, {}", m_archive.files, formatBytes(m_archive.uncompressed_bytes));
        }
        else
        {
            m_scan = m_scan_result;
            m_status = fmt::format("{} files, {} to compress", m_scan.files, formatBytes(m_scan.bytes));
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
        m_job.startCompress(m_inputs, m_output, m_options);
        m_job_kind = JobKind::Compress;
        m_mode = Mode::Compress;
        m_screen = Screen::Working;
        requestRedraw();
    }

    void App::beginExtract()
    {
        if (m_archive.path.empty())
            return;
        m_job.startExtract(m_archive.path, defaultExtractPath(m_archive.path), true);
        m_job_kind = JobKind::Extract;
        m_mode = Mode::Decompress;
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
        m_verify = {};
        m_screen = Screen::Working;
        requestRedraw();
    }

    void App::settleJob()
    {
        if (m_job.running() || m_screen != Screen::Working)
            return;

        auto snap = m_job.snapshot();
        if (snap.phase != Phase::Done && snap.phase != Phase::Failed && snap.phase != Phase::Cancelled)
            return;

        if (m_job_kind == JobKind::Verify || m_job_kind == JobKind::Extract)
        {
            m_verify = snap.verify;
            if (m_verify.ran)
                applyVerifyReport(m_archive, m_verify);
            m_status = snap.message.empty() ? snap.error : snap.message;
            m_screen = Screen::Decompress;
            m_mode = Mode::Decompress;
        }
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
                            m_options.store_threshold = 0;
                        requestRedraw();
                        return;
                    }
                }
                if (m_level_minus.contains(x, y))
                {
                    m_options.level = std::max(0, m_options.level - 1);
                    requestRedraw();
                    return;
                }
                if (m_level_plus.contains(x, y))
                {
                    m_options.level = std::min(10, m_options.level + 1);
                    requestRedraw();
                    return;
                }
                if (m_store_toggle.contains(x, y))
                {
                    m_options.store_threshold = m_options.store_threshold ? 0 : 95;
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
                if (m_close_btn.contains(x, y) && !m_job.running())
                {
                    settleJob();
                    if (m_screen == Screen::Working)
                    {
                        m_screen = Screen::Idle;
                        m_mode = Mode::None;
                    }
                    requestRedraw();
                    return;
                }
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

    void App::onKeyPress(Keycode code, u32 mask)
    {
        MANGO_UNREFERENCED(mask);
        if (code == KEYCODE_ESC)
        {
            if (m_job.running())
                m_job.cancel();
            else if (m_screen != Screen::Idle)
            {
                m_screen = Screen::Idle;
                m_mode = Mode::None;
                requestRedraw();
            }
            else
                m_window.requestQuit();
        }
        else if (code == KEYCODE_RETURN && m_screen == Screen::CompressDialog)
        {
            beginCompress();
        }
        else if (code == KEYCODE_RETURN && m_screen == Screen::Decompress)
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

        if (m_scan_running)
        {
            m_screen = Screen::Scanning;
            m_window.setTitle("Amber — scanning");
            m_window.requestFrameIn(1.0 / 30.0);
        }
        else if (m_screen == Screen::Scanning)
        {
            settleScan();
        }

        if (m_job.running())
        {
            m_screen = Screen::Working;
            m_window.setTitle(m_mode == Mode::Decompress ? "Amber — decompress" : "Amber — compress");
            m_window.requestFrameIn(1.0 / 30.0);
        }
        else
        {
            settleJob();
            auto snap = m_job.snapshot();
            if (m_screen == Screen::Working && (snap.phase == Phase::Done || snap.phase == Phase::Failed || snap.phase == Phase::Cancelled))
            {
                m_window.setTitle(fmt::format("Amber — {}", phaseName(snap.phase)));
            }
            else if (m_screen == Screen::Decompress)
            {
                m_window.setTitle(fmt::format("Amber — {}", m_archive.path));
            }
            else if (m_screen == Screen::CompressDialog)
            {
                m_window.setTitle("Amber — compress");
            }
            else
            {
                m_window.setTitle("Amber");
            }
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
            case Screen::Working: drawWorking(ui, width, height, m_job.snapshot()); break;
            case Screen::Decompress: drawDecompress(ui, width, height); break;
        }
    }

    void App::drawIdle(iris::Widgets& ui, int width, int height)
    {
        const auto& c = ui.colors;
        auto px = [&](int n) { return ui.px(n); };
        ui.canvas.draw({ 0, 0, width, px(48) }, c.panel);
        ui.label(px(18), px(24), "AMBER", c.yellow, 16);
        ui.label(px(92), px(24), "HBS archive tool", c.muted, 13);

        m_drop = { px(40), px(90), width - px(80), height - px(150) };
        ui.canvas.draw(m_drop, ui.hot(m_drop) ? c.hover : c.panel, std::max(1, px(1)));
        ui.label(width / 2, height / 2 - px(28), "Drop files to compress, or an archive to decompress", c.white, 18, true);
        ui.label(width / 2, height / 2 + px(4), "Compress mode writes HBS archives", c.muted, 13, true);
        ui.label(width / 2, height / 2 + px(24), "Decompress mode inspects, verifies, and extracts", c.muted, 13, true);

        if (!m_status.empty())
            ui.label(px(40), height - px(36), m_status, c.muted, 12);
    }

    void App::drawDialog(iris::Widgets& ui, int width, int height)
    {
        const auto& c = ui.colors;
        auto px = [&](int n) { return ui.px(n); };

        drawHeader(ui, width, "COMPRESS", "Create archive");

        int y = px(68);
        ui.label(px(24), y, "Inputs", c.muted, 12);
        y += px(22);
        const size_t show = std::min(m_inputs.size(), size_t(4));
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
        m_intent_btns.assign(4, {});
        const char* intents[] = { "Balanced", "Fast extract", "Small archive", "Store only" };
        const int intent_w = (width - px(48) - px(18)) / 4;
        for (int i = 0; i < 4; ++i)
        {
            m_intent_btns[size_t(i)] = { px(24) + i * (intent_w + px(6)), y, intent_w, px(32) };
            ui.button(m_intent_btns[size_t(i)], intents[i], int(m_options.intent) == i, true, 12);
        }
        y += px(40);
        ui.label(px(24), y, intentHint(m_options.intent), c.muted, 12);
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
        ui.button(m_level_minus, "−", false, m_options.level > 0, 14);
        ui.label(px(128), y + px(14), fmt::format("{}", m_options.level), c.white, 14, true);
        ui.button(m_level_plus, "+", false, m_options.level < 10, 14);

        m_store_toggle = { px(220), y, px(220), px(28) };
        ui.toggle(m_store_toggle, "Keep poorly compressed raw", m_options.store_threshold > 0);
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

        drawHeader(ui, width, m_mode == Mode::Decompress ? "DECOMPRESS" : "COMPRESS",
            snap.archive.empty() ? phaseName(snap.phase) : snap.archive);

        int y = px(60);
        ui.label(px(20), y, snap.message.empty() ? phaseName(snap.phase) : snap.message, c.white, 14);
        y += px(22);

        const float fraction = float(snap.fraction);
        drawBar(ui, { px(20), y, width - px(40), px(22) }, fraction, c.yellow);
        ui.label(width - px(28), y + px(11), fmt::format("{:.1f}%", fraction * 100.0f), c.ink, 12, true);
        y += px(30);

        const float ratio = snap.bytes_done ? float(std::min(1.0, snap.ratio)) : 0.0f;
        ui.label(px(20), y, "Ratio", c.muted, 11);
        drawBar(ui, { px(70), y - px(8), width - px(200), px(16) }, ratio == 0 ? 0 : std::min(1.0f, ratio), c.mint);
        ui.label(width - px(20), y, snap.bytes_done ? fmt::format("{:.1f}%", snap.ratio * 100.0) : "—", c.white, 12, true);
        y += px(24);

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
        stat(0, 0, "Input", formatBytes(snap.bytes_in));
        stat(1, 0, "Output", formatBytes(snap.bytes_out));
        stat(2, 0, "Ratio", snap.bytes_in ? fmt::format("{:.1f}%", snap.bytes_out * 100.0 / snap.bytes_in) : "—");
        stat(3, 0, "Time", formatDuration(m_job.running() ? snap.elapsed_ms : (snap.compress_ms ? snap.compress_ms : snap.elapsed_ms)));
        stat(0, 1, "Files", fmt::format("{}", snap.files));
        stat(1, 1, "Blocks", fmt::format("{} / {}", snap.blocks_done, snap.blocks_total));
        stat(2, 1, m_job.running() ? "ETA" : "Speed",
            m_job.running()
                ? (snap.eta_s > 0 ? formatDuration(u64(snap.eta_s * 1000.0)) : "—")
                : fmt::format("{:.1f} MB/s", snap.speed_mbs));
        stat(3, 1, "Method", snap.method.empty() ? "—" : fmt::format("{}-{}", snap.method, snap.level));
        y += stats_h + px(12);

        ui.label(px(20), y, "Workers", c.muted, 11);
        y += px(16);
        const int worker_h = px(22);
        const size_t workers = std::max(snap.worker_views.size(), snap.utilization.size());
        for (size_t i = 0; i < workers; ++i)
        {
            const bool busy = i < snap.worker_views.size() && snap.worker_views[i].busy;
            const float util = i < snap.utilization.size() ? snap.utilization[i]
                : (i < snap.worker_views.size() ? snap.worker_views[i].utilization : 0);
            Rect row { px(20), y, width - px(40), worker_h };
            ui.canvas.draw(row, c.idle);
            const int fill = int((row.w - 2) * std::clamp(busy ? std::max(util, 0.15f) : util, 0.0f, 1.0f));
            if (fill > 0)
                ui.canvas.draw({ row.x + 1, row.y + 1, fill, row.h - 2 }, busy ? c.yellow : c.quiet);
            std::string label = fmt::format("W{}", i);
            if (busy)
            {
                const auto& worker = snap.worker_views[i];
                label += fmt::format("  block {}  {}", worker.block_index, worker.label);
            }
            else
            {
                label += "  idle";
            }
            ui.caption({ row.x + px(8), row.y, row.w - px(16), row.h }, label, busy ? c.ink : c.muted, 11);
            y += worker_h + px(3);
            if (y > height - px(220))
                break;
        }

        y += px(8);
        ui.label(px(20), y, "Blocks", c.muted, 11);
        y += px(16);
        const int map_h = std::max(px(48), std::min(px(120), height - y - px(150)));
        Rect map { px(20), y, width - px(40), map_h };
        ui.canvas.draw(map, c.panel);
        if (!snap.blocks.empty())
        {
            const int gap = 1;
            const int count = int(snap.blocks.size());
            const int cols = std::max(1, int(std::ceil(std::sqrt(double(count) * map.w / std::max(1, map.h)))));
            const int rows = std::max(1, (count + cols - 1) / cols);
            const int cw = std::max(2, (map.w - gap) / cols);
            const int ch = std::max(2, (map.h - gap) / rows);
            for (int i = 0; i < count; ++i)
            {
                const int cx = map.x + (i % cols) * cw;
                const int cy = map.y + (i / cols) * ch;
                ui.canvas.draw({ cx + 1, cy + 1, std::max(1, cw - 1), std::max(1, ch - 1) },
                    blockColor(c, snap.blocks[size_t(i)]));
            }
        }
        y += map_h + px(10);

        ui.label(px(20), y, fmt::format("Small-file blocks  {} files  {}", snap.small_files, formatBytes(snap.small_file_bytes)), c.muted, 11);
        y += px(16);
        const int fill_h = px(14);
        const size_t fills = std::min(snap.small_fills.size(), size_t(12));
        if (fills == 0)
        {
            ui.label(px(20), y + px(6), "No fused small-file blocks", c.quiet, 12);
            y += px(20);
        }
        for (size_t i = 0; i < fills; ++i)
        {
            const SmallFill& fill = snap.small_fills[i];
            const float portion = fill.capacity ? float(fill.bytes) / float(fill.capacity) : 0;
            Rect bar { px(20), y, width - px(160), fill_h };
            BlockView dummy;
            dummy.state = fill.state;
            drawBar(ui, bar, portion, blockColor(c, dummy));
            ui.label(width - px(20), y + fill_h / 2,
                fmt::format("{} files  {}", fill.files, formatBytes(fill.bytes)), c.muted, 11, true);
            y += fill_h + px(4);
        }
        if (snap.small_fills.size() > fills)
        {
            ui.label(px(20), y, fmt::format("+ {} more small-file blocks", snap.small_fills.size() - fills), c.quiet, 11);
            y += px(16);
        }

        y = height - px(96);
        ui.label(px(20), y, fmt::format("ratio {:.1f}%    blocks {}    input {}    output {}",
            snap.bytes_in ? snap.bytes_out * 100.0 / snap.bytes_in : 0.0,
            snap.blocks_total,
            formatBytes(snap.bytes_in),
            formatBytes(snap.bytes_out)),
            c.white, 12);
        y += px(18);
        ui.label(px(20), y, fmt::format("large files {} → {} blocks    stored {} ({})    mmap files {}    merged {}    compressed {}",
            snap.large_files, snap.large_file_blocks,
            snap.stored_files, formatBytes(snap.stored_bytes),
            snap.mmap_files, snap.merged_blocks, snap.compressed_blocks),
            c.muted, 11);
        y += px(18);
        ui.label(px(20), y, fmt::format("scan {}   compress {}",
            formatDuration(snap.scan_ms), formatDuration(snap.compress_ms)),
            c.muted, 11);

        m_cancel_btn = { width - px(140), height - px(48), px(120), px(32) };
        m_close_btn = m_cancel_btn;
        if (m_job.running())
            ui.button(m_cancel_btn, "Cancel", false, true, 13);
        else
            ui.button(m_close_btn, snap.phase == Phase::Failed ? "Close" : "Done", true, true, 13);

        if (snap.phase == Phase::Failed)
            ui.caption({ px(20), height - px(44), width - px(180), px(24) }, snap.error, c.yellow, 12);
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
        ui.label(width - px(20), y, fmt::format("{:.1f}%", ratio * 100.0), c.white, 12, true);
        y += px(22);

        if (m_verify.ran)
        {
            Rect banner { px(16), y, width - px(32), px(32) };
            ui.canvas.draw(banner, m_verify.passed ? c.mint : fail);
            ui.label(px(28), y + px(16),
                m_verify.passed
                    ? fmt::format("VERIFY PASSED   {} files checked   {} skipped", m_verify.checked, m_verify.skipped)
                    : fmt::format("VERIFY FAILED   {} error{}   {} checked",
                        m_verify.errors, m_verify.errors == 1 ? "" : "s", m_verify.checked),
                c.ink, 13);
            y += px(40);
        }
        else if (!m_status.empty() && m_status.find("Extracted") != std::string::npos)
        {
            ui.label(px(20), y + px(8), m_status, c.mint, 12);
            y += px(22);
        }

        ui.label(px(20), y, m_archive.hbs ? "Block summary" : "Container", c.muted, 11);
        y += px(16);
        if (!m_archive.hbs)
        {
            ui.label(px(20), y, "Per-file extract through the Mango container index", c.muted, 12);
            y += px(22);
        }
        else         if (!m_archive.blocks_info.empty())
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

        if (m_archive.hbs)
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

        if (!m_archive.summary.methods.empty())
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
                    ui.label(row.x + row.w - px(8), row.y + row.h / 2, "PASS", c.mint, 11, true);
                else if (entry.verify == VerifyMark::Fail)
                    ui.label(row.x + row.w - px(8), row.y + row.h / 2,
                        fmt::format("FAIL {:08x}", entry.actual_checksum), fail, 11, true);
                else
                    ui.label(row.x + row.w - px(8), row.y + row.h / 2,
                        fmt::format("{:08x}", entry.checksum), c.quiet, 11, true);
            }
        }

        ui.scrollbar(m_list_bar, { list.x + list.w - px(8), list.y, px(6), list.h },
                     m_list_offset, visible, std::max(0, total - visible));

        m_extract_btn = { px(20), height - px(48), px(140), px(32) };
        m_verify_btn = { px(170), height - px(48), px(150), px(32) };
        m_close_btn = { px(330), height - px(48), px(100), px(32) };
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
