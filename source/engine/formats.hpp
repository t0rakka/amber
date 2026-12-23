/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <mango/filesystem/mapper.hpp>
#include <mango/filesystem/path.hpp>

namespace amber
{
    // Formats stored with Compressor::NONE. These payloads already use internal
    // compression, so a second bitstream pass rarely shrinks them. Keeping them
    // uncompressed also lets large files stay one mmap-friendly block.
    //
    // Containers are stored for the same reason: a nested archive remains
    // directly mappable, without first decompressing the parent just to reach
    // the child container.
    //
    // Edit this list to change automatic "none" selection. TGA, BMP, PCX, QOI
    // and similar lightly packed images stay compressible on purpose.
    inline constexpr const char* store_formats[] =
    {
        // images
        ".jpg", ".jpeg", ".jpe", ".jfif", ".jps", ".mpo",
        ".png", ".zpng",
        ".gif", ".webp", ".wp2",
        ".heic", ".heif", ".avif", ".jxl",
        ".jp2", ".j2k", ".j2c", ".jpc", ".jph", ".jhc",
        ".jxr", ".wdp",
        ".exr",
        ".dds", ".ktx", ".ktx2", ".pvr", ".pkm", ".astc",
        ".psd", ".psb",
        ".dng", ".cr2", ".cr3", ".crw", ".nef", ".nrw", ".arw", ".srf", ".sr2",
        ".raf", ".orf", ".rw2", ".pef", ".srw", ".x3f", ".erf", ".mrw",
        ".dcr", ".kdc", ".3fr", ".fff", ".iiq", ".mos", ".mef", ".rwl", ".gpr",

        // videos
        ".mp4", ".m4v", ".mov", ".qt", ".avi", ".mkv", ".webm", ".wmv",
        ".flv", ".f4v", ".mpg", ".mpeg", ".mpe", ".m1v", ".m2v",
        ".m2ts", ".mts", ".ts", ".vob", ".3gp", ".3g2", ".ogv",
        ".divx", ".xvid", ".asf", ".rm", ".rmvb",

        // audio
        ".mp3", ".aac", ".m4a", ".flac", ".ogg", ".oga", ".opus", ".wma",
        ".ac3", ".eac3", ".dts",

        // containers
        ".zip", ".zipx", ".cbz", ".apk", ".pk3",
        ".rar", ".cbr",
        ".7z", ".cb7",
        ".iso",
        ".hbs",

        // misc
        ".gz", ".bz2", ".xz", ".zst", ".lz4", ".br", ".cab", ".dmg",
        ".pdf", ".docx", ".xlsx", ".pptx", ".odt", ".ods", ".odp",
        ".epub",
    };

    inline std::string lowerExtension(std::string_view filename)
    {
        std::string extension = mango::filesystem::getExtension(std::string(filename));
        std::transform(extension.begin(), extension.end(), extension.begin(), [] (unsigned char c)
        {
            return char(std::tolower(c));
        });
        return extension;
    }

    inline std::string stripContainerSlash(std::string path)
    {
        while (!path.empty() && (path.back() == '/' || path.back() == '\\'))
            path.pop_back();
        return path;
    }

    inline bool isStoreFormat(std::string_view filename)
    {
        const std::string extension = lowerExtension(filename);
        for (const char* stored : store_formats)
        {
            if (extension == stored)
                return true;
        }
        return mango::filesystem::Mapper::isCustomMapper(std::string(filename));
    }

    inline bool isDecompressiblePath(const std::string& path)
    {
        const std::string cleaned = stripContainerSlash(path);
        return mango::filesystem::Mapper::isCustomMapper(cleaned);
    }
}
