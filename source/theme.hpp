/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#pragma once

#include <iris/widgets.hpp>

namespace amber::theme
{
    inline const iris::Color accent {1.28f, 0.48f, 0.055f, 1};
    inline const iris::Color amber_fill {1.10f, 0.24f, 0.018f, 1};
    inline const iris::Color cyan {0.045f, 0.72f, 1.05f, 1};
    inline constexpr float background = 0.008f;

    inline void apply(iris::Palette& colors)
    {
        colors.ink = iris::Color(0.004f, 0.005f, 0.007f, 1);
        colors.panel = iris::Color(0.009f, 0.021f, 0.034f, .78f);
        colors.idle = iris::Color(0.023f, 0.052f, 0.074f, .88f);
        colors.hover = iris::Color(0.036f, 0.125f, 0.172f, .92f);
        colors.quiet = iris::Color(0.20f, 0.21f, 0.24f, 1);
        colors.muted = iris::Color(0.40f, 0.56f, 0.65f, 1);
        colors.white = iris::Color(0.86f, 0.88f, 0.92f, 1);
        colors.yellow = accent;
        colors.lavender = iris::Color(0.12f, 0.56f, 0.88f, 1);
        colors.mint = iris::Color(0.08f, 0.83f, 0.62f, 1);
        colors.disabledField = colors.lavender * 0.22f + colors.panel * 0.78f;
    }

    inline void glass(iris::Widgets& ui, iris::Rect r, iris::Color tint)
    {
        if (r.w <= 2 || r.h <= 2)
            return;
        auto& canvas = ui.canvas;
        tint.w = .32f;
        canvas.draw(r, tint);
        canvas.draw({r.x+1, r.y+1, r.w-2, r.h-2}, iris::Color(.004f,.010f,.019f,.96f));
        tint.w = .055f;
        canvas.draw({r.x+1,r.y+1,r.w-2,r.h/2}, tint);
    }

    inline void checkbox(iris::Widgets& ui, iris::Rect r, std::string_view text, bool checked, bool enabled = true)
    {
        auto px = [&](int n) { return ui.px(n); };
        const auto& c = ui.colors;
        const auto tint = !enabled ? c.quiet : ui.hot(r) ? cyan : checked ? accent : c.muted;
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
        const auto color = active ? accent : hover ? cyan : c.quiet;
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

    inline constexpr const char* icons[] = { "icons/amber.jpg" };
    inline constexpr const char* fontFile = "fonts/IBMPlexSans-Regular.ttf";
}
