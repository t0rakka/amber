/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#include "app.hpp"
#include "theme.hpp"
#include <algorithm>
#include <cmath>
#include <fmt/format.h>

namespace amber
{
    namespace
    {
        double rate(u64 bytes, u64 ms)
        {
            return ms ? double(bytes) * 1000 / (1048576.0 * ms) : 0;
        }
    }

    std::string App::speedText(double speed)
    {
        return speed >= 8192 ? fmt::format("{:.1f} GiB/s", speed / 1024) : fmt::format("{:.1f} MiB/s", speed);
    }

    void App::updateInstruments()
    {
        auto& dial = m_instruments;
        dial = {};
        if ((m_screen == Screen::Idle && !theme::current.art.empty()) || m_result.changes)
            return;

        const bool report = m_screen == Screen::Report;
        const float dpi = m_window.getContentScale();
        const float w = float(m_renderer.width());
        const float h = float(m_renderer.height());
        dial.width = w;
        dial.height = h;
        dial.x = w * .5f;
        dial.y = h * .5f;
        // Themes without a photograph draw their own landing scene.
        if (m_screen == Screen::Idle)
        {
            static const auto epoch = mango::Time::ms();
            dial.mode = -2;
            dial.seconds = float(mango::Time::ms() - epoch) * .001f;
            return;
        }
        if (!report && m_screen != Screen::Working)
        {
            if (m_screen == Screen::Scanning || m_screen == Screen::CompressDialog)
                dial.seconds = float(mango::Time::ms() % 98175) * .001f;
            return;
        }

        const auto& job = m_result;
        auto& m = m_meter;
        const bool readback = job.phase == Phase::Verifying && job.readback_started;
        // The meter's byte counter must remain monotonic across the phase change.
        // HBS can defer an entire split file while deciding whether to fuse
        // it. Count the input once, never add encoder bytes to committed bytes.
        const u64 processed = std::max(job.input_consumed, job.bytes_done) + job.readback_done;
        const u64 time = job.elapsed_ms;
        const double dt = double(time - m.lastTime) / 1000;
        constexpr u64 pulseMs = 20;
        const u64 previousTick = m.lastTime / pulseMs;
        const u64 tick = time / pulseMs;
        m.lastTime = time;
        // A 320 ms trailing window suppresses bursts at block boundaries.
        // Sample by elapsed time, independently of display refresh rate.
        const u64 lastSample = m.count ? m.history[(m.count - 1) % 32].time : 0;
        if (tick > previousTick || (report && time > lastSample))
        {
            Meter::Sample start {};
            for (size_t i = m.count; i && m.count - i < 32; --i)
            {
                const auto& previous = m.history[(i-1) % 32];
                if (time - previous.time > 320 && start.time)
                    break;
                start = previous;
            }
            if (time <= 320)
                start = {};
            const double speed = rate(processed - start.bytes, time - start.time);
            m.history[m.count++ % 32] = {time, processed, speed};
        }
        const double current = m.count ? m.history[(m.count-1) % 32].speed : 0;
        m.peak = std::max(m.peak, current);
        const double average = rate(job.bytes_done, time);
        m.needle = report ? average : m.needle + (current - m.needle) * (1 - std::exp(-dt * 10));
        // The graph must contain every visible spike. The needle should
        // recover as soon as the short speed window drops a fast raw copy.
        const double visible = *std::max_element(m.pulse.begin(), m.pulse.end());
        auto scale = [](double& range, double target)
        {
            while (range < target)
                range *= 2;
            while (range > 20 && target < .4 * range)
                range *= .5;
        };
        const double live = std::max(current, m.needle);
        scale(m.range, report ? std::max(m.peak, average) : live);
        scale(m.graphRange, std::max(visible, live));

        const size_t busy = std::count_if(job.worker_views.begin(), job.worker_views.end(),
            [](const WorkerView& worker) { return worker.busy; });
        dial.activity = report ? 0 : float(std::min(1.0, m.needle / m.range * 2 + (busy ? .45 : 0.0)));
        m.travel += dt * (1 + 6 * m.needle / m.range) * dial.activity;
        dial.travel = float(m.travel);
        dial.seconds = float(time * .001);
        dial.speed = float(m.needle / m.range);
        if (report)
        {
            // Settle the pointer on the average without delaying the report.
            const double t = std::min(1.0, (mango::Time::ms() - m.finishedAt) / 550.0);
            const double ease = 1 - std::pow(1-t, 3);
            dial.speed = float(std::lerp(m.finalNeedle, average, ease) / m.range);
            dial.activity = float(1-t);
            dial.seconds += float(t * .55);
        }
        dial.peak = float((report ? m.peak : live) / m.range);
        dial.fraction = float(job.fraction);
        dial.mode = report ? -1 : m_job_kind == JobKind::Extract ? 2 : (readback || m_job_kind == JobKind::Verify) ? 3 : 1;

        if (!report && m_job_kind == JobKind::Compress && m_options.format != OutputFormat::Hbs)
            dial.mode = -1; // throughput, without the HBS block animation

        // Reserve the bottom strip for history, worker activity and actions.
        const float top = 60 * dpi;
        const float bottom = h - (report ? 76 : 174) * dpi;
        dial.y = (top + bottom) * .5f;
        dial.x = w * (report ? .235f : .5f);
        dial.radius = std::min(w * (report ? .19f : .237f), (bottom-top) * .435f);
        if (dial.radius < 82*dpi || (report && w < 780*dpi))
            dial.radius = 0;
        if (!report && h >= 370*dpi && w >= 220*dpi)
        {
            dial.graphX = w * .53f;
            dial.graphY = h - 140*dpi;
            dial.graphW = w - dial.graphX - 24*dpi;
            dial.graphH = 68*dpi;
        }

        // Preserve the 9.6 second span at 20 ms spacing. A frame can
        // straddle multiple ticks, so interpolate between observed rates.
        {
            const size_t count = m.pulse.size();
            const auto prior = m.pulse[previousTick % count];
            for (u64 n = std::min<u64>(tick - previousTick, count); n > 0; --n)
            {
                const auto t = tick - n + 1;
                m.pulse[t % count] = std::lerp(prior, current, double(t - previousTick) / (tick - previousTick));
            }
            std::array<float, 482> curve;
            for (size_t i = 0; i < count - 1; ++i)
                curve[i] = float(m.pulse[(tick + i + 2) % count] / m.graphRange);
            curve.back() = float(time % pulseMs) / pulseMs;
            m_renderer.setPulse(curve);
        }

        auto pack = [&](size_t i, double value)
        {
            dial.samples[i/4] |= uint32_t(std::clamp(value,0.0,1.0)*255 + .5) << ((i%4)*8);
        };
        for (size_t i = 0; i < 32; ++i)
        {
            // The compact summary and the full trace cover the same interval.
            pack(i, (i == 31 ? current : m.pulse[(tick + m.pulse.size() - (30-i)*16) % m.pulse.size()]) / m.graphRange);
            const size_t n = std::min<size_t>(32, job.ratio_count);
            const float ratio = n ? job.recent_ratios[(job.ratio_count - 1 - i%n)%32] : 1;
            pack(32+i, theme::current.pulse && i >= n ? 0 : ratio);
        }
    }

    void App::drawInstrument(iris::Widgets& ui)
    {
        const auto& d = m_instruments;
        if (d.radius <= 0)
            return;
        const int x = int(d.x), y = int(d.y);
        const auto& c = ui.colors;
        const float radius = d.radius;
        // Never round a running LZMA encoder to 0.0 GiB/s after a spike.
        const bool gib = m_meter.needle >= 8192;
        const double unit = gib ? 1024.0 : 1.0;
        const int points = std::clamp(int(38 * radius / ui.px(200)), 16, 54);
        const bool compact = radius < ui.px(150);
        if (theme::current.pulse)
        {
            const bool counting = m_screen == Screen::Working && m_job_kind == JobKind::Compress &&
                (m_result.phase == Phase::Scanning || m_result.phase == Phase::Planning);
            const auto value = counting ? fmt::format("{}", m_result.files) :
                gib ? fmt::format("{:.1f}", m_meter.needle / unit) : fmt::format("{:.0f}", m_meter.needle);
            const int size = std::clamp(int(.46f * radius / ui.px(100) * 100), 26, 108);
            const int center = y - int(.46f * radius);
            ui.label(x, center, value, iris::Color(1.20f, 1.42f, 1.72f, 1), size, true);
            const int halfWidth = int(radius);
            const int halfHeight = int(.365f * radius);
            m_renderer.glowReadout({x-halfWidth, center-halfHeight, 2*halfWidth, 2*halfHeight}, ui.px(size));
            const char* title = counting ? (m_result.phase == Phase::Scanning ? "SCANNING" : "PLANNING") :
                m_screen == Screen::Report ? "AVERAGE" : "LIVE";
            ui.label(x, y-int(.82f*radius), title, theme::current.secondary, compact ? 10 : 14, true);
            ui.label(x, y-int(.13f*radius), counting ? "FILES" : gib ? "GiB/s" : "MiB/s",
                     c.white, compact ? 10 : 14, true);
            // Match Galaxy's inset plot and its quarter-height grid lines.
            for (int tick = 0; tick <= 4; tick += compact ? 4 : 2)
            {
                const double mark = m_meter.graphRange * (4 - tick) / (4 * unit);
                const auto label = gib && tick != 4 ? fmt::format("{:.1f}", mark) : fmt::format("{:.0f}", mark);
                const float v = .07f + .87f * tick / 4;
                ui.label(x-int(.85f*radius), y+int((.04f+.70f*v)*radius), label, c.muted,
                         compact ? 9 : 12, true);
            }
            return;
        }
        for (int i = 0; i <= 10; i += compact ? 2 : 1)
        {
            const double a = (i - 5) * 0.471238898;
            ui.label(x + int(std::sin(a)*radius*.695), y - int(std::cos(a)*radius*.695),
                fmt::format("{:.0f}", m_meter.range * i / (10 * unit)), c.white, compact ? 9 : 12, true);
        }
        if (m_screen == Screen::Working && m_job_kind == JobKind::Compress &&
            (m_result.phase == Phase::Scanning || m_result.phase == Phase::Planning))
        {
            ui.label(x, y + int(.274f*radius), fmt::format("{}", m_result.files), c.white, points, true);
            ui.label(x, y + int(.449f*radius), "FILES", c.yellow, compact ? 10 : 14, true);
            ui.label(x, y + int(.71f*radius), m_result.phase == Phase::Scanning ? "SCANNING" : "PLANNING",
                     theme::current.secondary, compact ? 9 : 12, true);
            return;
        }
        ui.label(x, y + int(.274f*radius), gib ? fmt::format("{:.1f}", m_meter.needle / unit) : fmt::format("{:.0f}", m_meter.needle), c.white, points, true);
        ui.label(x, y + int(.449f*radius), gib ? "GiB/s" : "MiB/s", c.yellow, compact ? 10 : 14, true);
        ui.label(x, y + int(.71f*radius), m_screen == Screen::Report ? "AVERAGE" : "LIVE", theme::current.secondary, compact ? 9 : 12, true);
    }

    void App::drawWorking(iris::Widgets& ui, int width, int height, const ProgressSnapshot& snap)
    {
        auto px = [&](int n) { return ui.px(n); };
        const auto& c = ui.colors;
        const auto& d = m_instruments;
        const int margin = px(24);
        const bool readback = snap.phase == Phase::Verifying && snap.readback_started;
        const bool compress = m_job_kind == JobKind::Compress && !readback;
        const bool cancelling = m_job.progress().cancelled();
        const char* title = compress ? "COMPRESS" : readback ? "READBACK" :
                            m_job_kind != JobKind::Verify ? "EXTRACT" :
                            m_fast_verify ? "FAST VERIFY" : m_archive.can_fast_verify ? "FULL VERIFY" : "VERIFY";
        const bool encoding = compress && !cancelling && snap.phase == Phase::Compressing &&
                              m_options.format == OutputFormat::SevenZip && snap.bytes_done < snap.bytes_in;
        const bool limited = encoding && snap.limited_since && snap.elapsed_ms >= snap.limited_since + 350;
        const bool stalled = encoding && snap.elapsed_ms >= snap.last_input_ms + 500;
        const char* warning = limited ? "WARNING   /   7z parallelism limited" :
                              stalled ? "WARNING   /   7z waiting for progress" : nullptr;
        const auto flash = snap.elapsed_ms % 1200 < 800 ? c.yellow : c.muted;
        const bool compactWarning = warning && d.graphW <= 0;
        drawHeader(ui, width, compactWarning ? "WARNING" : title, compactWarning ? "" : snap.archive);
        if (compactWarning)
            ui.caption({px(228), px(12), std::max(0, width - px(460)), px(24)},
                       limited ? "7z parallelism limited" : "7z waiting for progress", flash, 12);
        drawInstrument(ui);

        if (d.radius > 0)
        {
            const int w = int(d.x - d.radius*1.1f) - 2*margin;
            const int top = int(d.y - d.radius*.98f);
            const int low = int(d.y + d.radius*.56f);
            auto value = [&](int x, int y, const char* name, const std::string& text, iris::Color tint)
            {
                if (w < px(92))
                    return;
                ui.canvas.draw({x-px(4),y,w+px(8),px(48)},iris::Color(.004f,.007f,.012f,.72f));
                ui.canvas.draw({x,y,px(22),px(2)}, tint);
                ui.caption({x,y+px(5),w,px(17)}, name, tint, 11);
                ui.caption({x,y+px(22),w,px(29)}, text, c.white, w < px(155) ? 16 : 22);
            };
            const int right = width - margin - w;
            value(margin,top,"PROCESSED",formatBytes(readback ? snap.readback_done : snap.bytes_done),theme::current.secondary);
            value(right,top,"PROGRESS",fmt::format("{:.1f} %", snap.fraction*100),c.yellow);
            value(margin,low,"PEAK",speedText(m_meter.peak),theme::current.secondary);
            if (compress)
            {
                const auto payload = snap.bytes_done ? fmt::format("PAYLOAD    /    {:.1f}%", 100*snap.ratio) : "PAYLOAD";
                value(right,low,payload.c_str(),formatBytes(snap.bytes_out),c.yellow);
            }
            else
                value(right,low,"TOTAL",formatBytes(readback ? snap.bytes_out : snap.bytes_in),c.yellow);
        }
        else
            ui.caption({margin,px(52),width-2*margin,px(30)},
                fmt::format("{}    {:.1f}%    {}",snap.message,snap.fraction*100,speedText(m_meter.needle)),c.white,14);

        if (d.graphW > 0 && m_job_kind == JobKind::Compress && m_options.format != OutputFormat::Hbs)
        {
            const int y = height - px(164);
            const int w = width/2 - margin;
            const char* label = m_options.format == OutputFormat::Zip ? "ZIP    /    PER FILE" :
                m_options.supportsSingleFileMode() && m_options.one_file ? "7z    /    ONE FILE AT A TIME" :
                "7z    /    NON-SOLID";
            ui.caption({margin, y, w, px(20)}, warning ? warning : label,
                       warning ? flash : theme::current.secondary, 12);
            ui.caption({margin, y + px(28), w, px(24)},
                fmt::format("{} files    /    {}", snap.files, formatBytes(snap.bytes_in)), c.white, 14);
            drawBar(ui, {margin, y + px(62), w, px(6)}, float(snap.fraction), theme::current.secondary);
            ui.caption({int(d.graphX), y, int(d.graphW), px(20)},
                "THROUGHPUT    /    AVG   " + speedText(snap.speed_mbs), theme::current.secondary, 12);
        }
        else if (d.graphW > 0)
        {
            int y = height - px(164);
            const int w = width/2 - margin;
            const size_t active = std::count_if(snap.worker_views.begin(), snap.worker_views.end(),
                [](const WorkerView& worker) {return worker.busy;});
            ui.caption({margin,y,w,px(20)},fmt::format("TASKS    {} / {}      BLOCKS    {} / {}",active,
                snap.worker_views.size(),snap.blocks_done,snap.blocks_total), c.muted, 12);
            ui.caption({int(d.graphX),y,int(d.graphW),px(20)},
                theme::current.pulse && d.radius > 0 && compress ?
                    "RECENT BLOCKS    /    STORED SIZE %" :
                    "THROUGHPUT    /    AVG   " + speedText(snap.speed_mbs), theme::current.secondary, 12);
            y += px(27);
            auto strip = [&](size_t n, auto color)
            {
                for (size_t i=0; i<n; ++i)
                {
                    const int start = int(i*w/n);
                    ui.canvas.draw({margin+start,y,std::max(1,int((i+1)*w/n)-start-1),px(12)},color(i));
                }
                y += px(19);
            };
            strip(snap.worker_views.size(),[&](size_t i){return snap.worker_views[i].busy ? c.yellow : c.idle;});
            strip(snap.activity_count,[&](size_t i){return blockColor(c,snap.activity[i]);});
            const auto& fill = snap.last_fill;
            if (fill.capacity)
            {
                ui.caption({margin,y,w,px(20)}, fmt::format("FUSION    {} files    {} / {}",fill.files,
                    formatBytes(fill.bytes),formatBytes(fill.capacity)),c.muted,11);
                drawBar(ui,{margin,y+px(22),w,px(3)},float(fill.bytes)/fill.capacity,theme::current.secondary);
            }
            else
            {
                const auto it = std::find_if(snap.worker_views.begin(),snap.worker_views.end(),
                    [](const WorkerView& worker) { return worker.busy; });
                ui.caption({margin,y,w,px(20)},it != snap.worker_views.end() ? it->label :
                    fmt::format("{} files    /    {}",snap.files,formatBytes(snap.bytes_in)),c.muted,12);
            }
        }
        drawBar(ui,{0,height-px(60),width,px(4)},float(snap.fraction),c.yellow);
        ui.caption({margin,height-px(48),width-px(196),px(32)},
            fmt::format("{}     /     {}     /     ETA  {}", cancelling ? "Cancelling…" : snap.message,
                formatDuration(snap.elapsed_ms), snap.eta_s > 0 ? formatDuration(u64(snap.eta_s*1000)) : "—"),c.white,13);
        m_cancel_btn = {width-px(144),height-px(48),px(120),px(32)};
        theme::button(ui,m_cancel_btn,"Cancel",false,!cancelling,13);
    }
}
