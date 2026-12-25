/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#pragma once

#include <iris/widgets.hpp>
#include <string>
#include <vector>

namespace amber::theme
{
    struct Theme
    {
        std::string id, name, art, shader;
        std::string texture, detail;
        std::string font = "fonts/IBMPlexSans-Regular.ttf";
        bool pulse = false;
        iris::Palette palette;
        iris::Color fill, secondary, glass;
        iris::Color traceCore {1.50f, 1.62f, 1.85f, 1};
        iris::Color traceInner {.33f, 2.1f, 5.6f, 1};
        iris::Color traceOuter {.045f, 1.45f, 10.8f, 1};
        std::string profile, music;
        float speedScale = 1;
        std::string idleLoop, pullLoop, highLoop, whineLoop, release, heavyLoop, scanLoop;
    };

    std::vector<std::string> discover();
    Theme load(const std::string& id);
    inline Theme current;
    inline constexpr float background = 0.008f;

    inline void glass(iris::Widgets& ui, iris::Rect r, iris::Color tint)
    {
        if (r.w <= 2 || r.h <= 2)
            return;
        auto& canvas = ui.canvas;
        tint.w = .32f;
        canvas.draw(r, tint);
        canvas.draw({r.x+1, r.y+1, r.w-2, r.h-2}, current.glass);
        tint.w = .055f;
        canvas.draw({r.x+1,r.y+1,r.w-2,r.h/2}, tint);
    }

    inline void checkbox(iris::Widgets& ui, iris::Rect r, std::string_view text, bool checked, bool enabled = true)
    {
        auto px = [&](int n) { return ui.px(n); };
        const auto& c = ui.colors;
        const auto tint = !enabled ? c.quiet : ui.hot(r) ? current.secondary : checked ? current.palette.yellow : c.muted;
        glass(ui, r, tint);
        const int x = r.x + px(9);
        const int y = r.y + r.h / 2;
        ui.canvas.draw({x, y-px(7), px(14), px(14)}, tint);
        ui.canvas.draw({x+px(1), y-px(6), px(12), px(12)}, c.ink);
        if (checked)
            ui.canvas.draw({x+px(3), y-px(4), px(8), px(8)}, tint);
        ui.caption({x+px(22), r.y, r.w-px(35), r.h}, text, !enabled ? c.quiet : checked ? c.yellow : c.white, 12);
    }

    inline void button(iris::Widgets& ui, iris::Rect r, std::string_view text,
                       bool active, bool enabled = true, int points = 13)
    {
        const auto& c = ui.colors;
        const bool hover = enabled && ui.hot(r);
        const auto color = active ? current.palette.yellow : hover ? current.secondary : c.quiet;
        if (active || hover)
        {
            auto halo = color;
            for (int n : {5, 2})
            {
                const int d = ui.px(n);
                halo.w = n == 5 ? .025f : .07f;
                ui.canvas.draw({r.x-d,r.y-d,r.w+2*d,r.h+2*d},halo);
            }
        }
        glass(ui,r,color);
        if (active || hover)
        {
            auto tint = color;
            tint.w = hover ? .24f : .14f;
            ui.canvas.draw(r,tint);
            ui.canvas.draw({r.x,r.y+r.h-ui.px(2),r.w,ui.px(2)},color);
        }
        ui.label(r.x+r.w/2,r.y+r.h/2,text,!enabled ? c.quiet : active ? c.yellow : c.white,points,true);
    }

}
