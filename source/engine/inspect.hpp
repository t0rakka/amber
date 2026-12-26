/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#pragma once

#include <mango/filesystem/hbs.hpp>
#include <mango/filesystem/mapper.hpp>
#include <string>
#include <utility>
#include <vector>

namespace amber
{
    enum class VerifyMark
    {
        Unknown,
        Pass,
        Fail,
        Skip,
    };

    struct ArchiveEntry
    {
        std::string name;
        mango::u64 size = 0;
        mango::u32 checksum = 0;
        mango::u32 method = 0;
        mango::u64 compressed = 0;
        bool folder = false;
        double packedPercent = -1; // Packed bytes as a percentage of original size, negative if unknown.
        bool estimated = false;
        bool compressed_entry = false;
        bool stored = true;
        size_t segments = 0;
        VerifyMark verify = VerifyMark::Unknown;
        mango::u32 actual_checksum = 0;
    };

    struct MethodCount
    {
        std::string name;
        mango::u32 method = 0;
        size_t blocks = 0;
        mango::u64 compressed = 0;
        mango::u64 uncompressed = 0;
    };

    struct BlockSummary
    {
        size_t compressed_blocks = 0;
        size_t stored_blocks = 0;
        size_t empty_blocks = 0;
        size_t fused_blocks = 0;
        size_t split_files = 0;
        mango::u64 payload_compressed = 0;
        mango::u64 payload_uncompressed = 0;
        mango::u64 smallest_block = 0;
        mango::u64 largest_block = 0;
        std::vector<MethodCount> methods;
    };

    struct ArchiveInfo
    {
        std::string path;
        mango::u64 archive_bytes = 0;
        mango::u64 uncompressed_bytes = 0;
        mango::u64 compressed_payload = 0;
        mango::u64 index_bytes = 0;
        size_t files = 0;
        size_t folders = 0;
        size_t blocks = 0;
        BlockSummary summary;
        std::vector<ArchiveEntry> entries;
        std::vector<mango::filesystem::hbs::Block> blocks_info;
        std::vector<mango::filesystem::hbs::File> files_info;
        bool hbs = false;
        bool can_fast_verify = false;
    };

    struct VerifyFileResult
    {
        std::string name;
        mango::u32 expected = 0;
        mango::u32 actual = 0;
        mango::u64 size = 0;
        bool ok = false;
        bool checked = false;
    };

    struct VerifyReport
    {
        bool ran = false;
        bool fast = false;
        bool payload_match = false;
        size_t affected = 0;
        std::vector<size_t> damaged_blocks;
        bool passed = false;
        mango::u32 errors = 0;
        mango::u32 checked = 0;
        mango::u32 skipped = 0;
        std::vector<VerifyFileResult> files;
    };

    ArchiveInfo inspectArchive(const std::string& path);
    ArchiveInfo inspectArchive(const std::string& path, const mango::filesystem::IndexCallback& callback);
    bool isHbsPath(const std::string& path);
    void applyVerifyReport(ArchiveInfo& archive, const VerifyReport& report);
}
