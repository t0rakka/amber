/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <unordered_set>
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
    inline const std::unordered_set<std::string_view> store_formats =
    {
        // images
        ".jpg", ".jpeg", ".jpe", ".jfif", ".jps", ".mpo",
        ".png", ".apng", ".zpng", ".svgz",
        ".gif", ".webp", ".wp2",
        ".heic", ".heics", ".heif", ".heifs", ".avif", ".avifs", ".jxl",
        ".jp2", ".j2k", ".j2c", ".jpc", ".jph", ".jhc",
        ".jxr", ".wdp", ".hdp", ".jpx", ".jpf", ".mj2", ".mjp2",
        ".mjpg", ".mjpeg", ".bpg",
        ".exr",
        ".dds", ".ktx", ".ktx2", ".pvr", ".pkm", ".astc",
        ".psd", ".psb", ".kra", ".ora", ".basis",
        ".dng", ".cr2", ".cr3", ".crw", ".nef", ".nrw", ".arw", ".srf", ".sr2",
        ".raf", ".orf", ".rw2", ".pef", ".srw", ".x3f", ".erf", ".mrw",
        ".dcr", ".kdc", ".3fr", ".fff", ".iiq", ".mos", ".mef", ".rwl", ".gpr",

        // videos
        ".mp4", ".m4v", ".mov", ".qt", ".avi", ".mkv", ".webm", ".wmv",
        ".flv", ".f4v", ".mpg", ".mpeg", ".mpe", ".m1v", ".m2v",
        ".m2ts", ".mts", ".ts", ".vob", ".3gp", ".3g2", ".ogv",
        ".divx", ".xvid", ".asf", ".rm", ".rmvb",
        ".h264", ".264", ".avc", ".h265", ".265", ".hevc", ".av1", ".ivf",
        ".m4s", ".m2t", ".m2p", ".3gpp", ".3gpp2", ".ogm",
        ".bik", ".bk2", ".smk",

        // audio
        ".mp3", ".aac", ".m4a", ".flac", ".ogg", ".oga", ".opus", ".wma",
        ".ac3", ".eac3", ".ec3", ".dts", ".dtshd", ".thd", ".mka",
        ".mp2", ".m4b", ".m4p", ".m4r", ".alac", ".aax", ".amr",
        ".spx", ".weba", ".ape", ".wv", ".mpc", ".tta", ".tak", ".ofr",

        // containers
        ".zip", ".zipx", ".cbz", ".pk3", ".pk4", ".pkz",
        ".rar", ".cbr",
        ".7z", ".cb7",
        ".iso",
        ".hbs",

        // Compressed streams and tar aliases. Plain tar still benefits from compression.
        ".gz", ".gzip", ".tgz", ".taz", ".bgz", ".bgzf", ".z",
        ".bz", ".bz2", ".bzip2", ".tbz", ".tbz2", ".tb2",
        ".xz", ".txz", ".lzma", ".tlz", ".lz", ".lzip", ".lz4", ".lzo", ".lrz",
        ".zst", ".zstd", ".tzst", ".br", ".zlib", ".deflate",
        ".cab", ".dmg", ".xar", ".arj", ".lha", ".lzh", ".ace",

        // Software packages and extensions
        ".jar", ".war", ".ear", ".aar", ".jmod", ".apk", ".aab", ".apks", ".xapk",
        ".ipa", ".whl", ".egg", ".pyz", ".gem", ".nupkg", ".snupkg", ".vsix",
        ".xpi", ".crx", ".appx", ".appxbundle", ".msix", ".msixbundle",
        ".deb", ".udeb", ".rpm", ".snap", ".squashfs", ".flatpak", ".conda",

        // Documents, publications and ZIP-based asset formats
        ".pdf", ".epub", ".xps", ".oxps", ".djvu", ".djv",
        ".docx", ".docm", ".dotx", ".dotm", ".xlsx", ".xlsm", ".xlsb",
        ".xltx", ".xltm", ".xlam", ".pptx", ".pptm", ".potx", ".potm",
        ".ppsx", ".ppsm", ".sldx", ".sldm", ".ppam", ".vsdx", ".vsdm",
        ".odt", ".ods", ".odp", ".odg", ".odf", ".ott", ".ots", ".otp", ".otg",
        ".idml", ".kmz", ".3mf", ".dwfx", ".mxl",

        // Web fonts and compressed resource bundles
        ".woff", ".woff2", ".unitypackage", ".love", ".mcpack", ".mcworld",
        ".mcaddon", ".sb3",
    };

    inline std::string lowerExtension(std::string_view filename)
    {
        std::string extension(mango::filesystem::getExtension(filename));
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

    inline bool isGitPack(std::string_view name)
    {
        // Git pack entries already contain deflated data. Do not classify
        // arbitrary game assets with a .pack extension as Git archives.
        constexpr std::string_view prefix = "objects/pack/pack-";
        const auto pos = name.rfind(prefix);
        if (pos == name.npos || (pos && name[pos - 1] != '/') || !name.ends_with(".pack"))
            return false;
        const auto id = name.substr(pos + prefix.size(), name.size() - pos - prefix.size() - 5);
        return (id.size() == 40 || id.size() == 64) &&
               id.find_first_not_of("0123456789abcdef") == id.npos;
    }

    inline bool isStoreFormat(std::string_view filename)
    {
        const std::string extension = lowerExtension(filename);
        if (store_formats.contains(extension) || (extension == ".pack" && isGitPack(filename)))
            return true;
        return mango::filesystem::Mapper::isCustomMapper(std::string(filename));
    }

    inline bool isDecompressiblePath(const std::string& path)
    {
        const std::string cleaned = stripContainerSlash(path);
        return mango::filesystem::Mapper::isCustomMapper(cleaned);
    }
}
