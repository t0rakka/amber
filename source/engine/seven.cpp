// Amber non-solid 7z writer. Copyright (C) 2026 Twilight Finland 3D Oy Ltd.
#include "archive.hpp"
#include <mango/core/string.hpp>
#include <algorithm>

namespace amber::archive
{
    struct SevenHeader : Header
    {
        // Leading ones encode the number of trailing little-endian bytes.
        void number(u64 value)
        {
            for (int i = 0; i < 8; ++i)
            {
                if (value < (u64(1) << (7 * (i + 1))))
                {
                    push_back(u8((0xff00u >> i) | (value >> (8 * i))));
                    le(value, i);
                    return;
                }
            }
            push_back(255);
            le(value, 8);
        }

        void property(u8 id, Bytes bytes)
        {
            push_back(id);
            number(bytes.size());
            append(bytes);
        }
    };

    void sevenFinish(Output& out, const std::vector<Entry>& entries, mango::Compressor::Method method, int level)
    {
        SevenHeader h;
        h.push_back(1); // Header
        Header names, empty, files;
        names.push_back(0); // inline UTF-16LE
        size_t streams = 0, blanks = 0;
        auto bit = [](Header& bits, size_t i, bool set)
        {
            if (!(i % 8))
                bits.push_back(0);
            if (set)
                bits.back() |= u8(0x80 >> (i % 8));
        };
        for (size_t i = 0; i < entries.size(); ++i)
        {
            const auto& e = entries[i];
            bit(empty, i, !e.size);
            if (!e.size)
                bit(files, blanks++, !e.directory);
            else
                ++streams;
            std::string_view name(e.name);
            if (e.directory)
                name.remove_suffix(1);
            for (char16_t ch : mango::utf16_from_utf8(name))
                names.le(ch, 2);
            names.le(0, 2);
        }
        if (streams)
        {
            h.insert(h.end(), {4, 6, 0}); // MainStreamsInfo, PackInfo, PackPos
            h.number(streams);
            h.push_back(9);
            for (const auto& e : entries)
                if (e.size)
                    h.number(e.packed);
            h.insert(h.end(), {0, 7, 11}); // End, UnpackInfo, Folder
            h.number(streams);
            h.push_back(0);
            for (const auto& e : entries)
            {
                if (!e.size)
                    continue;
                // One coder per nonempty stream. The low nibble gives the ID
                // length, and bit 5 signals a length-prefixed property block.
                using mango::Compressor;
                h.push_back(1);
                switch (e.compressed ? method : Compressor::NONE)
                {
                    case Compressor::NONE:
                        h.insert(h.end(), {1, 0});
                        break;
                    case Compressor::LZMA:
                        h.insert(h.end(), {0x23, 3, 1, 1, 5});
                        h.append(e.properties);
                        break;
                    case Compressor::LZMA2:
                        h.insert(h.end(), {0x21, 0x21, 1});
                        h.append(e.properties);
                        break;
                    case Compressor::DEFLATE:
                        h.insert(h.end(), {3, 4, 1, 8});
                        break;
                    case Compressor::BZIP2:
                        h.insert(h.end(), {3, 4, 2, 2});
                        break;
                    case Compressor::ZSTD:
                        // 7-Zip Zstd extension, version, level and reserved bytes.
                        h.insert(h.end(), {0x24, 4, 0xf7, 0x11, 1, 5, 1, 5,
                                           u8(std::clamp(level * 2, 1, 20)), 0, 0});
                        break;
                    default:
                        MANGO_EXCEPTION("Unsupported 7z method.");
                }
            }
            h.push_back(12); // CodersUnpackSize
            for (const auto& e : entries)
                if (e.size)
                    h.number(e.size);
            h.insert(h.end(), {10, 1}); // CRC, all defined
            for (const auto& e : entries)
                if (e.size)
                    h.le(e.crc, 4);
            h.insert(h.end(), {0, 8, 0, 0}); // default one substream per folder
        }
        h.push_back(5); // FilesInfo
        h.number(entries.size());
        if (blanks)
        {
            h.property(14, empty);
            h.property(15, files);
        }
        h.property(17, names);
        if (!entries.empty())
        {
            Header times; // defined bitset followed by inline data
            times.resize(2 + (entries.size() + 7) / 8);
            using Ticks = std::chrono::duration<std::int64_t, std::ratio<1, 10000000>>;
            for (size_t i = 0; i < entries.size(); ++i)
            {
                if (entries[i].directory)
                    continue;
                times[1 + i / 8] |= u8(0x80 >> (i % 8));
                auto ticks = std::chrono::duration_cast<Ticks>(entries[i].modified.time_since_epoch());
                times.le(ticks.count() + 116444736000000000LL, 8); // FILETIME epoch
            }
            h.property(20, times);
        }
        h.insert(h.end(), {0, 0});

        SevenHeader start;
        start.le(out.position - 32, 8);
        start.le(h.size(), 8);
        start.le(h.checksum(), 4);
        out.put(h);
        Header signature;
        signature.insert(signature.end(), {0x37, 0x7a, 0xbc, 0xaf, 0x27, 0x1c, 0, 4});
        signature.le(start.checksum(), 4);
        signature.append(start);
        out.file.seekp(0);
        out.file.write(reinterpret_cast<const char*>(signature.data()), 32);
        if (out.verify)
            out.checksum = mango::crc32c_combine(mango::crc32c(0, {signature.data(), signature.size()}), out.checksum, out.position - 32);
    }
}
