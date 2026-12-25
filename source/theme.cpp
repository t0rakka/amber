/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#include "theme.hpp"
#include "assets.hpp"
#include <mango/filesystem/file.hpp>
#include <algorithm>
#include <cmath>
#include <map>
#include <sstream>

namespace amber::theme
{
    std::vector<std::string> discover()
    {
        std::vector<std::string> ids;
        mango::filesystem::Path folder(assets::data(), "themes/");
        for (const auto& entry : folder.getIndex())
        {
            if (!entry.isDirectory())
                continue;
            auto id = entry.name;
            if (id.ends_with('/'))
                id.pop_back();
            if (folder.isFile(id + "/theme.cfg"))
                ids.push_back(id);
        }
        std::sort(ids.begin(), ids.end());
        return ids;
    }

    Theme load(const std::string& id)
    {
        Theme t;
        t.id = id;
        const auto root = "themes/" + id + "/";
        t.music = root + "music/elevator";
        mango::filesystem::File file(assets::data(), root + "theme.cfg");
        std::istringstream input(std::string(reinterpret_cast<const char*>(file.data()), file.size()));
        std::map<std::string, iris::Color*> colors {
            {"traceCore", &t.traceCore},
            {"traceInner", &t.traceInner},
            {"traceOuter", &t.traceOuter},
            {"accent", &t.palette.yellow},
            {"fill", &t.fill},
            {"secondary", &t.secondary},
            {"glass", &t.glass},
            {"ink", &t.palette.ink},
            {"panel", &t.palette.panel},
            {"idle", &t.palette.idle},
            {"hover", &t.palette.hover},
            {"quiet", &t.palette.quiet},
            {"muted", &t.palette.muted},
            {"white", &t.palette.white},
            {"lavender", &t.palette.lavender},
            {"mint", &t.palette.mint},
        };
        std::map<std::string, std::string*> paths {
            {"art", &t.art},
            {"texture", &t.texture},
            {"detail", &t.detail},
            {"shader", &t.shader},
            {"font", &t.font},
            {"idleLoop", &t.idleLoop},
            {"pullLoop", &t.pullLoop},
            {"highLoop", &t.highLoop},
            {"whineLoop", &t.whineLoop},
            {"release", &t.release},
            {"heavyLoop", &t.heavyLoop},
            {"scanLoop", &t.scanLoop},
        };
        int version = 0;
        std::string line, key;
        while (std::getline(input, line))
        {
            if (line.ends_with('\r'))
                line.pop_back();
            std::istringstream row(line);
            if (!(row >> key) || key.starts_with('#'))
                continue;
            if (key == "version")
                row >> version;
            else if (key == "name")
                std::getline(row >> std::ws, t.name);
            else if (key == "gauge")
            {
                std::string gauge;
                row >> gauge;
                if (gauge != "pulse" && gauge != "dial")
                    MANGO_EXCEPTION("{}: unknown gauge {}", id, gauge);
                t.pulse = gauge == "pulse";
            }
            else if (key == "profile")
                row >> t.profile;
            else if (key == "speedScale")
                row >> t.speedScale;
            else if (auto i = colors.find(key); i != colors.end())
            {
                float r, g, b, a;
                if (!(row >> r >> g >> b >> a) || !std::isfinite(r+g+b+a) || a < 0 || a > 1)
                    MANGO_EXCEPTION("{}: invalid color {}", id, key);
                *i->second = iris::Color(r,g,b,a);
                colors.erase(i);
            }
            else if (auto i = paths.find(key); i != paths.end())
            {
                std::string path;
                row >> path;
                if (path.empty() || path.starts_with('/') || path.find("..") != std::string::npos ||
                    path.find_first_of(":\\") != std::string::npos)
                    MANGO_EXCEPTION("{}: invalid path for {}", id, key);
                *i->second = root + path;
            }
            else
                MANGO_EXCEPTION("{}: unknown theme key {}", id, key);

            std::string extra;
            if (row.fail() || (row >> extra))
                MANGO_EXCEPTION("{}: invalid value for {}", id, key);
        }
        // Legacy manifests inherit the original Galaxy trace.
        for (auto optional : {"traceCore", "traceInner", "traceOuter"})
            colors.erase(optional);
        if (!colors.empty())
            MANGO_EXCEPTION("{}: missing color {}", id, colors.begin()->first);
        if (version != 1 || t.name.empty() || !(t.speedScale > 0 && t.speedScale <= 100) ||
            (t.profile != "v8" && t.profile != "silent"))
            MANGO_EXCEPTION("{}: invalid theme settings", id);
        if (t.texture.empty() != t.detail.empty())
            MANGO_EXCEPTION("{}: texture and detail must be supplied together", id);
        if (!t.art.empty() && !assets::data().isFile(t.art))
            MANGO_EXCEPTION("{}: missing theme artwork {}", id, t.art);
        for (const auto& path : {t.shader, t.font})
            if (path.empty() || !assets::data().isFile(path))
                MANGO_EXCEPTION("{}: missing theme asset {}", id, path);

        // The V8 mixer uses the recordings together or synthesizes the whole bank.
        if (t.profile == "v8")
        {
            for (const auto* clip : {&t.idleLoop, &t.pullLoop, &t.highLoop, &t.whineLoop,
                                     &t.release, &t.heavyLoop, &t.scanLoop})
            {
                if (clip->empty() || !assets::data().isFile(*clip))
                {
                    t.idleLoop.clear();
                    break;
                }
            }
        }

        auto& p = t.palette;
        p.disabledField = p.lavender * 0.22f + p.panel * 0.78f;
        return t;
    }
}
