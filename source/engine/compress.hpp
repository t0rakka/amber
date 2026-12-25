/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#pragma once

#include "progress.hpp"

#include <mango/filesystem/mapper.hpp>
#include <string>
#include <vector>

namespace amber
{
    enum class Intent
    {
        Balanced,
        FastDecompress,
        SmallArchive,
        StoreOnly,
    };

    struct CompressOptions
    {
        std::string method = "zstd";
        int level = 6;
        size_t store_threshold = 95;
        Intent intent = Intent::Balanced;
        bool verify_write = false;
        bool keep_raw = true;
    };

    struct InputScan
    {
        mango::u64 files = 0;
        mango::u64 folders = 0;
        mango::u64 bytes = 0;
    };

    CompressOptions applyIntent(Intent intent, CompressOptions options);
    const char* intentName(Intent intent);
    const char* intentHint(Intent intent);
    InputScan scanInputs(const std::vector<std::string>& inputs, const mango::filesystem::IndexCallback& callback = {});

    // Runs the archive writer (mango/filesystem/hbs.hpp) with the formats.hpp store list and
    // reports to Progress.
    void compressArchive(const std::vector<std::string>& inputs,
                         const std::string& archive,
                         const CompressOptions& options,
                         Progress& progress);
}
