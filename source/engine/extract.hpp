/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#pragma once

#include "progress.hpp"

#include <string>

namespace amber
{
    void extractArchive(const std::string& archive,
                        const std::string& destination,
                        bool verify,
                        Progress& progress);

    void verifyArchive(const std::string& archive, Progress& progress, bool fast = false);
}
