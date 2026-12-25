/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#include "extract.hpp"
#include "archive.hpp"
#include "inspect.hpp"
#include "formats.hpp"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <mango/filesystem/hbs.hpp>

namespace amber
{
    using namespace mango;
    using namespace mango::filesystem;

    namespace
    {
        void checkMember(std::string name)
        {
            std::replace(name.begin(), name.end(), '\\', '/');
            const std::filesystem::path path(name);
            if (name.empty() || name.front() == '/' || path.has_root_path() ||
                name.find('\0') != std::string::npos || std::find(path.begin(), path.end(), "..") != path.end())
                MANGO_EXCEPTION("Invalid archive member: {}", name);
        }

        // Forwards the events from the archive reader to the UI
        class ProgressObserver : public hbs::ReadObserver
        {
        public:
            ProgressObserver(const hbs::Archive& archive, Progress& progress)
                : m_archive(archive)
                , m_progress(progress)
            {
            }

            void onUpdate(u64 bytes, u64 total_bytes) override
            {
                m_progress.setExtract(bytes, total_bytes);
                m_progress.setUtilization(ThreadPool::getInstance().utilization());
            }

            void onTaskBegin(size_t block) override
            {
                s_worker = m_progress.acquireWorker(block, fmt::format("block {}", block));
                m_progress.setBlockState(block, BlockState::Compressing);
            }

            void onTaskEnd(size_t block) override
            {
                MANGO_UNREFERENCED(block);
                m_progress.releaseWorker(s_worker);
            }

            void onBlock(size_t block) override
            {
                const hbs::Block& info = m_archive.blocks[block];
                m_progress.completeBlock(block, info.uncompressed, info.compressed, BlockState::Done);
            }

            bool isCancelled() const override
            {
                return m_progress.cancelled();
            }

        private:
            // onTaskBegin() and onTaskEnd() are called from the same thread
            static inline thread_local int s_worker = -1;

            const hbs::Archive& m_archive;
            Progress& m_progress;
        };

        VerifyReport makeReport(const hbs::Archive& archive, const hbs::ReadResult& result)
        {
            VerifyReport report;
            report.ran = true;

            auto error = result.errors.begin();

            for (size_t i = 0; i < archive.files.size(); ++i)
            {
                const hbs::File& file = archive.files[i];
                if (file.segments.empty())
                    continue;

                VerifyFileResult entry;
                entry.name = file.filename;
                entry.expected = file.checksum;
                entry.actual = file.checksum;
                entry.size = file.size;
                entry.ok = true;

                // the errors are in the same order as the files
                if (error != result.errors.end() && error->file == i)
                {
                    entry.actual = error->checksum;
                    entry.ok = false;
                    ++error;
                }

                entry.checked = file.checksum || !entry.ok;
                ++(entry.checked ? report.checked : report.skipped);
                if (!entry.ok)
                    ++report.errors;

                report.files.push_back(std::move(entry));
            }

            report.passed = report.errors == 0;
            return report;
        }

        void processArchive(ConstMemory memory,
            const std::string& destination,
            bool extract,
            bool check_checksums,
            Progress& progress, bool fast = false)
        {
            const hbs::Archive archive = hbs::readArchive(memory);

            std::vector<BlockView> views;
            views.reserve(archive.blocks.size());
            for (const auto& block : archive.blocks)
            {
                BlockView view;
                view.uncompressed = block.uncompressed;
                view.compressed = block.compressed;
                view.state = BlockState::Pending;
                view.kind = block.method == Compressor::NONE ? BlockKind::StoreRaw : BlockKind::Large;
                views.push_back(std::move(view));
            }
            progress.setLayout(std::move(views), {}, 0, 0, 0, 0, 0);

            u64 bytes = 0;
            u64 folders = 0;
            for (const auto& file : archive.files)
            {
                if (extract)
                    checkMember(file.filename);
                bytes += file.size;
                folders += file.segments.empty();
            }

            progress.setScan(archive.files.size() - folders, folders, fast ? memory.size : bytes, 0);
            progress.beginWorkers(std::max(1, ThreadPool::getInstance().size()));
            progress.setPhase(extract ? Phase::Extracting : Phase::Verifying,
                extract ? "Extracting blocks" : fast ? "Checking stored bytes" : "Verifying file contents");

            ProgressObserver observer(archive, progress);
            if (fast)
            {
                auto stored = hbs::verifyStoredArchive(archive, &observer);
                VerifyReport report;
                report.ran = true;
                report.fast = true;
                report.passed = stored.passed();
                report.payload_match = stored.payload_match;
                report.checked = u32(archive.blocks.size());
                report.errors = u32(stored.damaged_blocks.size());
                report.damaged_blocks = std::move(stored.damaged_blocks);
                report.affected = stored.affected_files.size();
                // A shared block can implicate several files. No file CRC was computed.
                for (size_t i : stored.affected_files)
                {
                    VerifyFileResult entry;
                    entry.name = archive.files[i].filename;
                    entry.checked = true;
                    entry.ok = false;
                    report.files.push_back(std::move(entry));
                }
                progress.setVerifyReport(std::move(report));
                return;
            }
            hbs::ReadResult result;

            if (extract)
            {
                hbs::ReadOptions options;
                options.checksum = check_checksums;
                result = hbs::extractArchive(archive, destination, options, &observer);
            }
            else
            {
                result = hbs::verifyArchive(archive, &observer);
            }

            if (check_checksums)
                progress.setVerifyReport(makeReport(archive, result));
        }

        struct GenericEntry
        {
            std::string name;
            u64 size = 0;
            u32 checksum = 0;
            bool folder = false;
        };

        void collectGeneric(const Path& path, const std::string& prefix, std::vector<GenericEntry>& entries)
        {
            for (auto& node : path)
            {
                if (node.isDirectory())
                {
                    if (node.isContainer())
                        continue;

                    GenericEntry folder;
                    folder.name = removePrefix(path.pathname() + node.name, prefix);
                    folder.folder = true;
                    entries.push_back(folder);
                    collectGeneric(Path(path, node.name), prefix, entries);
                }
                else
                {
                    GenericEntry entry;
                    entry.name = removePrefix(path.pathname() + node.name, prefix);
                    entry.size = node.size;
                    entry.checksum = node.checksum;
                    entries.push_back(std::move(entry));
                }
            }
        }

        void processGeneric(const std::string& archive,
                            const std::string& destination,
                            bool extract,
                            bool check_checksums,
                            Progress& progress)
        {
            Path root(archive + "/");
            std::vector<GenericEntry> entries;
            collectGeneric(root, root.pathname(), entries);

            const bool zip = check_checksums && lowerExtension(archive) == ".zip";
            if (zip)
            {
                auto sums = archive::zipChecksums(archive);
                for (auto& entry : entries)
                {
                    if (entry.folder)
                        continue;
                    auto it = sums.find(entry.name);
                    if (it == sums.end())
                        MANGO_EXCEPTION("Missing ZIP checksum: {}", entry.name);
                    entry.checksum = it->second;
                    sums.erase(it);
                }
                if (!sums.empty())
                    MANGO_EXCEPTION("ZIP directory contains unreadable files.");
            }

            u64 total_bytes = 0;
            u64 file_count = 0;
            u64 folder_count = 0;
            for (const auto& entry : entries)
            {
                if (extract)
                    checkMember(entry.name);
                if (entry.folder)
                    ++folder_count;
                else
                {
                    ++file_count;
                    total_bytes += entry.size;
                }
            }

            progress.setScan(file_count, folder_count, total_bytes, 0);
            progress.setPhase(extract ? Phase::Extracting : Phase::Verifying,
                extract ? "Extracting files" : "Verifying files");

            VerifyReport report;
            report.ran = check_checksums;
            u64 done = 0;

            for (const auto& entry : entries)
            {
                if (progress.cancelled())
                    MANGO_EXCEPTION("Cancelled.");

                if (entry.folder)
                {
                    if (extract)
                        std::filesystem::create_directories(destination + entry.name);
                    continue;
                }

                File file(root, entry.name);
                ConstMemory memory = file;
                if (memory.size != entry.size)
                    MANGO_EXCEPTION("Incomplete file: {}", entry.name);

                if (extract)
                {
                    const std::string pathname = destination + entry.name;
                    const std::string folder = getPath(pathname);
                    if (!folder.empty())
                        std::filesystem::create_directories(folder);
                    OutputFileStream output(pathname);
                    if (memory.size)
                        output.write(memory.address, memory.size);
                }

                VerifyFileResult result;
                result.name = entry.name;
                result.expected = entry.checksum;
                result.size = entry.size;
                if (check_checksums && (zip || entry.checksum))
                {
                    result.actual = crc32(0, memory);
                    result.checked = true;
                    result.ok = result.actual == entry.checksum;
                    ++report.checked;
                    if (!result.ok)
                        ++report.errors;
                }
                else
                {
                    ++report.skipped;
                    result.ok = true;
                }
                report.files.push_back(std::move(result));

                done += entry.size;
                progress.setExtract(done, total_bytes);
            }

            report.passed = report.errors == 0;
            if (check_checksums)
                progress.setVerifyReport(std::move(report));
        }
    }

    void extractArchive(const std::string& archive,
                        const std::string& destination,
                        bool verify,
                        Progress& progress)
    {
        progress.setArchive(archive);
        std::string dest = destination;
        if (!dest.empty() && dest.back() != '/' && dest.back() != '\\')
            dest += '/';

        if (isHbsPath(archive))
        {
            File archive_file(archive);
            processArchive(archive_file, dest, true, verify, progress);
        }
        else
        {
            processGeneric(stripContainerSlash(archive), dest, true, verify, progress);
        }
        progress.finishRead(true, dest);
    }

    void verifyArchive(const std::string& archive, Progress& progress, bool fast)
    {
        progress.setArchive(archive);
        if (isHbsPath(archive))
        {
            File archive_file(archive);
            processArchive(archive_file, {}, false, true, progress, fast);
        }
        else
        {
            if (fast)
                MANGO_EXCEPTION("Fast verification requires an HBS 1.1 archive.");
            processGeneric(stripContainerSlash(archive), {}, false, true, progress);
        }
        progress.finishRead(false, {});
    }
}
