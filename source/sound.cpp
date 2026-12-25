#include "app.hpp"
#include "theme.hpp"
#include <algorithm>
#include <cmath>
#include <fmt/format.h>

namespace amber
{
    void App::updateSound()
    {
        if (!m_sound.enabled())
            return;

        using audio::Cue;
        Cue cue = Cue::Quiet;
        float load = 0;
        if (m_screen == Screen::Scanning)
        {
            cue = Cue::Scan;
            const auto files = m_scan_current.load();
            load = files > m_soundScan ? std::min(1.f, float(files - m_soundScan)/50) : .15f;
            m_soundScan = files;
        }
        else if (m_screen == Screen::Working && !m_result.changes)
        {
            if (m_result.phase == Phase::Scanning || m_result.phase == Phase::Planning ||
                m_result.phase == Phase::Indexing)
                cue = Cue::Scan;
            else if (m_result.phase == Phase::Verifying || m_job_kind == JobKind::Verify)
                cue = Cue::Verify;
            else if (m_job_kind == JobKind::Extract)
                cue = Cue::Extract;
            else
            {
                const auto& method = m_options.method;
                const bool heavy = method == "lzma" || method == "lzma2" ||
                                   method == "bzip2" || method == "ppmd8";
                cue = heavy ? Cue::Heavy : Cue::Compress;
            }
            load = float(std::clamp(m_result.ratio, 0.0, 1.0));
            if (m_job.progress().cancelled())
                cue = Cue::Cancel;
        }
        else if (m_screen == Screen::Report)
        {
            cue = m_result.phase == Phase::Cancelled ? Cue::Cancel :
                  m_result.phase == Phase::Failed ? Cue::Fail : Cue::Done;
        }
        else if (m_screen == Screen::Idle && !m_status.empty())
            cue = Cue::Fail;

        // Absolute speed keeps pitch continuous when the gauge changes scale.
        const bool driving = cue == Cue::Compress || cue == Cue::Extract;
        const double audioSpeed = m_meter.needle * (driving ? theme::current.speedScale : 1.0);
        // The truck reaches cruising RPM at a lower throughput than the V8.
        const float speed = cue == Cue::Heavy
            ? float(std::log1p(audioSpeed / 12) / std::log1p(250.0 / 12))
            : float(std::log1p(audioSpeed / 80) / std::log1p(4096.0 / 80));
        if (m_screen != Screen::Scanning)
            m_soundScan = 0;
        m_sound.update(cue, speed, load, m_result.eta_s, m_result.elapsed_ms);
    }

    bool App::soundInput(MouseButton button, int count)
    {
        if (theme::current.profile == "silent")
            return false;
        using namespace mango;
        const int x = m_mouse_x, y = m_mouse_y;
        if (button == MOUSEBUTTON_LEFT && m_volumeDrag)
        {
            m_volumeDrag = count > 0;
            m_sound.setVolume(float(x - m_volume.x) / std::max(1, m_volume.w));
            return true;
        }
        const bool speaker = m_speaker.contains(x, y);
        const bool volume = m_sound.enabled() && m_volume.contains(x, y);
        if (!speaker && !volume)
            return false;
        if (button == MOUSEBUTTON_WHEEL && m_sound.enabled())
            m_sound.setVolume(m_sound.volume() + count / 2400.f);
        if (button == MOUSEBUTTON_LEFT && count == 1)
        {
            if (speaker)
                m_sound.toggle();
            else
            {
                m_volumeDrag = true;
                m_sound.setVolume(float(x - m_volume.x) / std::max(1, m_volume.w));
            }
        }
        return true;
    }

    void App::drawSound(iris::Widgets& ui, int width)
    {
        if (theme::current.profile == "silent")
            return;
        const auto px = [&](int n) { return ui.px(n); };
        const bool on = m_sound.enabled();
        const int w = px(m_sound.unavailable() ? 128 : 92);
        const bool idle = m_screen == Screen::Idle;
        const int center = idle ? m_drop.y + m_drop.h - px(28) : px(24);
        const bool slider = width >= px(idle ? 250 : 450) && !m_sound.unavailable();
        const int right = idle ? (width + w + (slider ? px(96) : 0)) / 2 : width - px(14);
        m_speaker = {right - w, center - px(15), w, px(30)};
        const auto color = on ? theme::current.secondary : ui.hot(m_speaker) ? ui.colors.white : ui.colors.muted;
        theme::glass(ui, m_speaker, color);
        const int x = m_speaker.x + px(10);
        // Equalizer glyph follows the same speed as the engine tone.
        for (int i = 0; i < 4; ++i)
        {
            const int h = on ? px(4 + int((6+i*2) * (.6f + .4f*std::sin(m_instruments.seconds*17+i*2)))) : px(2);
            ui.canvas.draw({x + px(i*4),center-h/2,px(2),h},color);
        }
        const auto label = m_sound.unavailable() ? "NO AUDIO" :
            on ? fmt::format("FX   {:.0f}%", 100*m_sound.volume()) : std::string("FX   OFF");
        ui.label(x+px(21),center,label,color,11);
        m_volume = {};
        if (idle && slider && !on)
            ui.label(m_speaker.x-px(56),center,"M  /  Sound",ui.colors.muted,11,true);
        if (on && slider)
        {
            m_volume = {m_speaker.x-px(96),m_speaker.y,px(80),px(30)};
            const int fill = int(m_volume.w*m_sound.volume());
            ui.canvas.draw({m_volume.x,center-px(2),m_volume.w,px(4)},ui.colors.idle);
            ui.canvas.draw({m_volume.x,center-px(2),fill,px(4)},theme::current.secondary);
            ui.canvas.draw({m_volume.x+fill-px(2),center-px(6),px(4),px(12)},
                ui.hot(m_volume) || m_volumeDrag ? ui.colors.white : theme::current.secondary);
        }
    }
}
