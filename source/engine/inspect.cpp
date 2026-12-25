/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#include "inspect.hpp"

#include <algorithm>
#include <cctype>
#include <map>
#include <unordered_map>
#include <mango/mango.hpp>
#include "formats.hpp"

namespace amber
{
    using namespace mango;
    using namespace mango::filesystem;

    bool isHbsPath(const std::string& path)
    {
        return lowerExtension(stripContainerSlash(path)) == ".hbs";
    }

    static std::string methodName(u32 method)
    {
        try
        {
            return getCompressor(Compressor::Method(method)).name;
        }
        catch (...)
        {
            return fmt::format("method {}", method);
        }
    }

    static void collect(const Path& path, const std::string& prefix, ArchiveInfo& info, const IndexCallback& callback)
    {
        for (auto& node : path)
        {
            if (node.isDirectory())
            {
                if (node.isContainer())
                    continue;

                ArchiveEntry folder;
                folder.name = removePrefix(path.pathname() + node.name, prefix);
                folder.folder = true;
                info.entries.push_back(folder);
                ++info.folders;
                collect(Path(path, node.name), prefix, info, callback);
            }
            else
            {
                ArchiveEntry entry;
                entry.name = removePrefix(path.pathname() + node.name, prefix);
                entry.size = node.size;
                entry.checksum = node.checksum;
                entry.compressed_entry = node.isCompressed();
                entry.stored = !node.isCompressed();

                FileMetadata metadata;
                if (path.getMetadata(metadata, node.name))
                {
                    entry.method = u32(metadata.method);
                    entry.compressed = metadata.compressed;
                    info.compressed_payload += metadata.compressed;
                    entry.stored = metadata.method == Compressor::NONE;
                }

                info.uncompressed_bytes += node.size;
                info.entries.push_back(std::move(entry));
                ++info.files;
                if (callback)
                    callback(info.files, 0);
            }
        }
    }

    static void summarize(ArchiveInfo& info)
    {
        BlockSummary& summary = info.summary;
        std::map<u32, MethodCount> methods;

        for (const auto& block : info.blocks_info)
        {
            summary.payload_compressed += block.compressed;
            summary.payload_uncompressed += block.uncompressed;

            if (block.uncompressed == 0 && block.compressed == 0)
            {
                ++summary.empty_blocks;
                continue;
            }

            if (summary.smallest_block == 0 || block.uncompressed < summary.smallest_block)
                summary.smallest_block = block.uncompressed;
            summary.largest_block = std::max(summary.largest_block, block.uncompressed);

            if (block.method == Compressor::NONE)
                ++summary.stored_blocks;
            else
                ++summary.compressed_blocks;

            MethodCount& count = methods[block.method];
            count.method = block.method;
            count.name = methodName(block.method);
            ++count.blocks;
            count.compressed += block.compressed;
            count.uncompressed += block.uncompressed;
        }

        std::map<u32, size_t> uses;
        for (const auto& file : info.files_info)
        {
            if (file.segments.size() > 1)
                ++summary.split_files;
            for (const auto& segment : file.segments)
                ++uses[segment.block];
        }

        for (const auto& item : uses)
        {
            if (item.second > 1)
                ++summary.fused_blocks;
        }

        std::unordered_map<std::string, const hbs::File*> by_name;
        by_name.reserve(info.files_info.size());
        for (const auto& file : info.files_info)
            by_name.emplace(file.filename, &file);

        for (auto& entry : info.entries)
        {
            if (entry.folder)
                continue;

            auto found = by_name.find(entry.name);
            if (found == by_name.end())
                continue;

            const hbs::File& file = *found->second;
            entry.segments = file.segments.size();
            entry.checksum = file.checksum;
            if (!file.segments.empty())
            {
                const auto& block = info.blocks_info[file.segments.front().block];
                entry.method = block.method;
                entry.stored = block.method == Compressor::NONE;
                entry.compressed_entry = block.method != Compressor::NONE;
                if (file.segments.size() == 1)
                    entry.compressed = block.compressed;
            }
        }

        for (auto& item : methods)
            summary.methods.push_back(item.second);

        std::sort(summary.methods.begin(), summary.methods.end(), [] (const MethodCount& a, const MethodCount& b)
        {
            return a.blocks > b.blocks;
        });
    }

    ArchiveInfo inspectArchive(const std::string& path)
    {
        return inspectArchive(path, {});
    }

    ArchiveInfo inspectArchive(const std::string& path, const IndexCallback& callback)
    {
        ArchiveInfo info;
        info.path = stripContainerSlash(path);
        info.hbs = isHbsPath(info.path);

        File file(info.path);
        info.archive_bytes = file.size();

        if (info.hbs)
        {
            hbs::Archive archive = hbs::readArchive(file, callback);
            info.can_fast_verify = archive.supportsStoredVerification();
            info.blocks = archive.blocks.size();
            info.index_bytes = archive.index_bytes;
            info.blocks_info = std::move(archive.blocks);
            info.files_info = std::move(archive.files);

            const u64 total = info.files_info.size();
            u64 current = 0;
            for (const auto& file_entry : info.files_info)
            {
                ArchiveEntry entry;
                entry.name = file_entry.filename;
                entry.size = file_entry.size;
                entry.checksum = file_entry.checksum;
                entry.segments = file_entry.segments.size();
                entry.folder = file_entry.segments.empty();
                if (entry.folder)
                {
                    ++info.folders;
                }
                else
                {
                    ++info.files;
                    info.uncompressed_bytes += file_entry.size;
                    if (!file_entry.segments.empty())
                    {
                        const auto& block = info.blocks_info[file_entry.segments.front().block];
                        entry.method = block.method;
                        entry.stored = block.method == Compressor::NONE;
                        entry.compressed_entry = block.method != Compressor::NONE;
                        if (file_entry.segments.size() == 1)
                            entry.compressed = block.compressed;
                        info.compressed_payload += entry.compressed;
                    }
                }
                info.entries.push_back(std::move(entry));
                if (callback)
                    callback(++current, total);
            }
            summarize(info);
        }
        else
        {
            Path root(info.path + "/", callback);
            collect(root, root.pathname(), info, callback);
            info.summary.payload_uncompressed = info.uncompressed_bytes;
            info.summary.payload_compressed = info.compressed_payload ? info.compressed_payload : info.archive_bytes;
        }

        std::sort(info.entries.begin(), info.entries.end(), [] (const ArchiveEntry& a, const ArchiveEntry& b)
        {
            if (a.folder != b.folder)
                return a.folder && !b.folder;
            return a.name < b.name;
        });

        return info;
    }

    void applyVerifyReport(ArchiveInfo& archive, const VerifyReport& report)
    {
        std::unordered_map<std::string_view, const VerifyFileResult*> results;
        results.reserve(report.files.size());
        for (const auto& file : report.files)
            results.emplace(file.name, &file);

        for (auto& entry : archive.entries)
        {
            entry.verify = VerifyMark::Unknown;
            if (entry.folder)
                continue;
            if (auto i = results.find(entry.name); i != results.end())
            {
                const auto& result = *i->second;
                if (result.checked && !report.fast)
                    entry.checksum = result.expected;
                entry.actual_checksum = result.actual;
                entry.verify = !result.checked ? VerifyMark::Skip : result.ok ? VerifyMark::Pass : VerifyMark::Fail;
            }
        }
    }
}
