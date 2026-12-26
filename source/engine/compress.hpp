/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#pragma once

#include "progress.hpp"

#include <mango/core/compress.hpp>
#include <mango/filesystem/mapper.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace amber
{
    enum class Intent
    {
        Fast,
        Balanced,
        Maximum,
        FastDecompress,
        StoreOnly,
    };

    enum class OutputFormat { Hbs, Zip, SevenZip };

    inline bool supportsCodec(OutputFormat format, std::string_view method)
    {
        if (format == OutputFormat::Hbs || method == "none" || method == "deflate")
            return true;
        if (format == OutputFormat::Zip)
            return method == "zlib";
        return method == "lzma" || method == "lzma2" || method == "bzip2" || method == "zstd";
    }

    struct CompressOptions
    {
        OutputFormat format = OutputFormat::Hbs;
        std::string method = "zstd";
        int level = 2;
        size_t store_threshold = 95;
        Intent intent = Intent::Balanced;
        bool verify_write = false;
        bool keep_raw = true;
        bool one_file = false;

        bool supportsSingleFileMode() const
        {
            return format == OutputFormat::SevenZip && (method == "lzma" || method == "lzma2");
        }

        mango::CompressionLevels levels() const { return mango::getCompressor(method).levels(); }
        int minLevel() const { return levels().minimum; }
        int maxLevel() const { return levels().maximum; }
        bool storesOnly() const { return method == "none" || (method == "zstd" && level == 0); }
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

    // HBS delegates to Mango. ZIP and non-solid 7z use Amber writers.
    void compressArchive(const std::vector<std::string>& inputs,
                         const std::string& archive,
                         const CompressOptions& options,
                         Progress& progress);
}
