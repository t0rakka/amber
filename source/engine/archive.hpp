// Amber archive writers. Copyright (C) 2026 Twilight Finland 3D Oy Ltd.
#pragma once

#include "compress.hpp"
#include <mango/core/crc32.hpp>
#include <fstream>
#include <chrono>
#include <span>
#include <unordered_map>

namespace amber::archive
{
    using mango::u8;
    using mango::u16;
    using Bytes = std::span<const u8>;

    struct Header : std::vector<u8>
    {
        void le(u64 value, int bytes)
        {
            for (int i = 0; i < bytes; ++i)
                push_back(u8(value >> (8 * i)));
        }
        void append(Bytes bytes) { insert(end(), bytes.begin(), bytes.end()); }
        u32 checksum() const { return mango::crc32(0, {data(), size()}); }
    };

    struct Entry
    {
        std::string name;
        bool directory = false;
        u64 size = 0;
        u64 packed = 0;
        u64 offset = 0;
        u32 crc = 0;
        Header properties;
        bool compressed = false;
        std::chrono::system_clock::time_point modified {};
    };

    struct Output
    {
        std::ofstream file;
        u64 position = 0;
        u32 checksum = 0;
        bool verify = false;
        void put(Bytes data);
    };

    std::unordered_map<std::string, u32> zipChecksums(const std::string& path);
    void zipLocal(Output&, const Entry&);
    void zipFinish(Output&, const std::vector<Entry>&);
    void sevenFinish(Output&, const std::vector<Entry>&, mango::Compressor::Method, int level);

    void write(const std::vector<std::string>& inputs, const std::string& path,
               const CompressOptions& options, Progress& progress);
}
