/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#pragma once

#include <mango/filesystem/path.hpp>

namespace amber::assets
{
    void initialize();
    const mango::filesystem::Path& data();
}
