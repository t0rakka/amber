// Amber ZIP writer. Copyright (C) 2026 Twilight Finland 3D Oy Ltd.
#include "archive.hpp"
#include <mango/filesystem/file.hpp>
#include <algorithm>
#include <ctime>

namespace amber::archive
{
    // Use ZIP64 fields only for values that overflow classic ZIP. Extra fields
    // must follow sentinel order, including when only the offset overflows.
    static Header record(const Entry& e, bool central)
    {
        Header h, extra;
        const bool large = e.size >= UINT32_MAX || e.packed >= UINT32_MAX;
        const bool farOffset = central && e.offset >= UINT32_MAX;
        if (large || farOffset)
        {
            extra.le(1, 2);
            extra.le((large ? 16 : 0) + (farOffset ? 8 : 0), 2);
            if (large)
            {
                extra.le(e.size, 8);
                extra.le(e.packed, 8);
            }
            if (farOffset)
                extra.le(e.offset, 8);
        }
        h.le(central ? 0x02014b50 : 0x04034b50, 4);
        if (central)
            h.le(45, 2);
        h.le(extra.empty() ? 20 : 45, 2);
        h.le(0x800, 2); // UTF-8
        h.le(e.compressed ? 8 : 0, 2);
        // DOS local time has two-second resolution.
        std::tm local {};
        std::time_t time = std::chrono::system_clock::to_time_t(e.modified);
#ifdef _WIN32
        localtime_s(&local, &time);
#else
        localtime_r(&time, &local);
#endif
        if (e.directory || local.tm_year < 80 || local.tm_year > 207)
            h.le(33u << 16, 4);
        else
        {
            h.le((local.tm_hour << 11) | (local.tm_min << 5) | (local.tm_sec / 2), 2);
            h.le(((local.tm_year - 80) << 9) | ((local.tm_mon + 1) << 5) | local.tm_mday, 2);
        }
        h.le(e.crc, 4);
        h.le(large ? UINT32_MAX : e.packed, 4);
        h.le(large ? UINT32_MAX : e.size, 4);
        h.le(e.name.size(), 2);
        h.le(extra.size(), 2);
        if (central)
        {
            h.le(0, 6);
            h.le(e.directory ? 16 : 0, 4);
            h.le(farOffset ? UINT32_MAX : e.offset, 4);
        }
        h.insert(h.end(), e.name.begin(), e.name.end());
        h.append(extra);
        return h;
    }

    void zipLocal(Output& out, const Entry& entry)
    {
        out.put(record(entry, false));
    }

    void zipFinish(Output& out, const std::vector<Entry>& entries)
    {
        const u64 start = out.position;
        for (const auto& entry : entries)
            out.put(record(entry, true));
        const u64 length = out.position - start;
        const u64 count = entries.size();
        Header h;
        const bool zip64 = start >= UINT32_MAX || length >= UINT32_MAX || count >= UINT16_MAX;
        if (zip64)
        {
            h.le(0x06064b50, 4);
            h.le(44, 8);
            h.le(45, 2);
            h.le(45, 2);
            h.le(0, 8);
            h.le(count, 8);
            h.le(count, 8);
            h.le(length, 8);
            h.le(start, 8);
            h.le(0x07064b50, 4);
            h.le(0, 4);
            h.le(out.position, 8);
            h.le(1, 4);
        }
        h.le(0x06054b50, 4);
        h.le(0, 4);
        h.le(std::min<u64>(UINT16_MAX, count), 2);
        h.le(std::min<u64>(UINT16_MAX, count), 2);
        h.le(std::min<u64>(UINT32_MAX, length), 4);
        // Some readers (including Mango) use this sentinel to find the ZIP64
        // locator even when only the entry count crossed its classic limit.
        h.le(zip64 ? UINT32_MAX : start, 4);
        h.le(0, 2);
        out.put(h);
    }

    // Mango currently omits ZIP CRCs from FileInfo. Use central records since
    // streaming ZIP writers may leave the local CRC blank (data descriptors).
    std::unordered_map<std::string, u32> zipChecksums(const std::string& path)
    {
        mango::filesystem::File file(path);
        auto read = [&](u64 offset, unsigned count) -> u64
        {
            if (offset > file.size() || count > file.size() - offset)
                MANGO_EXCEPTION("Truncated ZIP directory.");
            u64 value = 0;
            for (unsigned i = 0; i < count; ++i)
                value |= u64(file.data()[offset + i]) << (8 * i);
            return value;
        };
        if (file.size() < 22)
            MANGO_EXCEPTION("Missing ZIP directory.");
        u64 end = file.size() - 22;
        while (read(end, 4) != 0x06054b50 || end + 22 + read(end + 20, 2) != file.size())
        {
            if (!end || file.size() - end >= 22 + 65535)
                MANGO_EXCEPTION("Missing ZIP directory.");
            --end;
        }
        u64 count = read(end + 10, 2);
        u64 pos = read(end + 16, 4);
        if (end >= 20 && read(end - 20, 4) == 0x07064b50)
        {
            u64 record = read(end - 12, 8);
            if (end < 76 || record > end - 76 || read(record, 4) != 0x06064b50)
                MANGO_EXCEPTION("Invalid ZIP64 directory.");
            count = read(record + 32, 8);
            pos = read(record + 48, 8);
            end = record;
        }
        std::unordered_map<std::string, u32> sums;
        for (u64 i = 0; i < count; ++i)
        {
            if (pos > end || end - pos < 46 || read(pos, 4) != 0x02014b50)
                MANGO_EXCEPTION("Invalid ZIP directory entry.");
            const u64 length = read(pos + 28, 2);
            const u64 bytes = 46 + length + read(pos + 30, 2) + read(pos + 32, 2);
            if (bytes > end - pos)
                MANGO_EXCEPTION("Truncated ZIP directory entry.");
            std::string name(reinterpret_cast<const char*>(file.data() + pos + 46), length);
            std::replace(name.begin(), name.end(), '\\', '/');
            if (!name.ends_with('/') && !sums.emplace(name, u32(read(pos + 16, 4))).second)
                MANGO_EXCEPTION("Duplicate ZIP filename: {}", name);
            pos += bytes;
        }
        return sums;
    }
}
