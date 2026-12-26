/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#include "compress.hpp"
#include "formats.hpp"
#include "archive.hpp"

#include <fmt/format.h>
#include <mango/filesystem/hbs.hpp>

namespace amber
{
    using namespace mango;
    using namespace mango::filesystem;

    namespace
    {
        BlockKind blockKind(hbs::LayoutBlock::Kind kind)
        {
            switch (kind)
            {
                case hbs::LayoutBlock::Kind::Single: return BlockKind::Large;
                case hbs::LayoutBlock::Kind::Split: return BlockKind::SplitPart;
                case hbs::LayoutBlock::Kind::Merged: return BlockKind::SmallMerge;
                case hbs::LayoutBlock::Kind::Stored: return BlockKind::StoreRaw;
            }
            return BlockKind::Large;
        }

        // Forwards the events from the archive writer to the UI
        class ProgressObserver : public hbs::InputObserver
        {
        public:
            ProgressObserver(Progress& progress)
                : m_progress(progress)
                , m_time0(Time::ms())
            {
            }

            void onPhase(Phase phase) override
            {
                switch (phase)
                {
                    case Phase::Gather:
                        m_progress.setPhase(amber::Phase::Scanning, "Scanning files");
                        break;
                    case Phase::Plan:
                        m_progress.setPhase(amber::Phase::Planning, "Planning blocks");
                        break;
                    case Phase::Write:
                        m_progress.beginWorkers(std::max(1, ThreadPool::getInstance().size()));
                        m_progress.setPhase(amber::Phase::Compressing, "Compressing blocks");
                        break;
                    case Phase::Index:
                        m_progress.setPhase(amber::Phase::Indexing, "Writing index");
                        break;
                }
            }

            void onGather(const hbs::Inputs& inputs, u64 current, u64 total) override
            {
                MANGO_UNREFERENCED(current);
                MANGO_UNREFERENCED(total);
                m_progress.setScan(inputs.files.size(), inputs.folders.size(), inputs.bytes, Time::ms() - m_time0);
            }

            void onLayout(const hbs::Layout& layout) override
            {
                m_layout = &layout;

                std::vector<BlockView> views;
                std::vector<SmallFill> fills;
                size_t merged = 0, split = 0, store = 0, small_files = 0;
                size_t large_files = 0, stored_files = 0, mmap_files = 0;
                u64 small_bytes = 0, stored_bytes = 0;

                views.reserve(layout.blocks.size());
                for (size_t i = 0; i < layout.blocks.size(); ++i)
                {
                    const hbs::LayoutBlock& block = layout.blocks[i];

                    BlockView view;
                    view.kind = blockKind(block.kind);
                    view.uncompressed = block.bytes;
                    view.file_count = block.sources.size();
                    view.part_index = block.part_index;
                    view.part_count = block.part_count;
                    views.push_back(std::move(view));

                    switch (block.kind)
                    {
                        case hbs::LayoutBlock::Kind::Single:
                            break;
                        case hbs::LayoutBlock::Kind::Split:
                            ++split;
                            if (block.part_index == 0)
                                ++large_files;
                            break;
                        case hbs::LayoutBlock::Kind::Merged:
                            ++merged;
                            small_files += block.sources.size();
                            small_bytes += block.bytes;
                            fills.push_back({ i, block.bytes, hbs::merge_block_size, block.sources.size() });
                            break;
                        case hbs::LayoutBlock::Kind::Stored:
                            ++store;
                            stored_files += block.sources.size();
                            stored_bytes += block.bytes;
                            if (block.bytes > hbs::small_file_size && block.sources.size() == 1)
                                ++mmap_files;
                            break;
                    }
                }

                m_progress.setLayout(std::move(views), std::move(fills), merged, split, store, small_files, small_bytes);
                m_progress.setPlanStats(large_files, split, stored_files, stored_bytes, mmap_files);
            }

            void onUpdate() override
            {
                m_progress.setUtilization(ThreadPool::getInstance().utilization());
            }

            void onTaskBegin(size_t block) override
            {
                s_worker = m_progress.acquireWorker(block, title(block));
            }

            void onTaskEnd(size_t block) override
            {
                MANGO_UNREFERENCED(block);
                m_progress.releaseWorker(s_worker);
            }

            void onStage(size_t block, Stage stage) override
            {
                BlockState state = BlockState::Pending;
                switch (stage)
                {
                    case Stage::Read: state = BlockState::Reading; break;
                    case Stage::Compress: state = BlockState::Compressing; break;
                    case Stage::Write: state = BlockState::Writing; break;
                    case Stage::Wait: state = BlockState::Pending; break;
                }
                m_progress.setBlockState(block, state);
            }

            void onInput(u64 bytes) override
            {
                m_progress.advanceInput(bytes);
            }

            void onWriteProgress(u64 input, u64 payload) override
            {
                m_progress.setWritten(input, payload);
            }

            void onBlock(size_t block, u64 uncompressed, u64 compressed, Result result) override
            {
                BlockState state = BlockState::Done;
                switch (result)
                {
                    case Result::Compressed: state = BlockState::Done; break;
                    case Result::Stored: state = BlockState::Stored; break;
                    case Result::Fused: state = BlockState::Fused; break;
                }
                m_progress.completeBlock(block, uncompressed, compressed, state);
            }

            bool isCancelled() const override
            {
                return m_progress.cancelled();
            }

        private:
            std::string title(size_t index) const
            {
                const hbs::LayoutBlock& block = m_layout->blocks[index];
                if (block.sources.size() == 1)
                    return m_layout->files[block.sources[0].file].name;
                return fmt::format("{} files", block.sources.size());
            }

            // onTaskBegin() and onTaskEnd() are called from the same thread
            static inline thread_local int s_worker = -1;

            Progress& m_progress;
            const hbs::Layout* m_layout = nullptr;
            u64 m_time0;
        };
    }

    const char* intentName(Intent intent)
    {
        switch (intent)
        {
            case Intent::Fast: return "Fast";
            case Intent::Balanced: return "Balanced";
            case Intent::Maximum: return "Maximum";
            case Intent::FastDecompress: return "Fast extract";
            case Intent::StoreOnly: return "Store";
        }
        return "Custom";
    }

    const char* intentHint(Intent intent)
    {
        switch (intent)
        {
            case Intent::Fast: return "Favor compression speed";
            case Intent::Balanced: return "Balance speed and archive size";
            case Intent::Maximum: return "Favor smaller archives";
            case Intent::FastDecompress: return "Favor fast extraction";
            case Intent::StoreOnly: return "Copy files with checksums";
        }
        return "";
    }

    CompressOptions applyIntent(Intent intent, CompressOptions options)
    {
        options.intent = intent;
        options.keep_raw = true;
        options.store_threshold = intent == Intent::Maximum ? 98 : 95;
        if (intent == Intent::StoreOnly)
        {
            options.method = "none";
            options.store_threshold = 0;
        }
        else if (options.format == OutputFormat::Zip)
            options.method = "deflate";
        else if (intent == Intent::Maximum)
            options.method = "lzma2";
        else if (options.format == OutputFormat::SevenZip)
            options.method = intent == Intent::Balanced ? "lzma" : "deflate";
        else
            options.method = intent == Intent::FastDecompress ? "lz4" : "zstd";

        // Optional codecs may be absent. The UI disables those presets.
        static const auto codecs = getCompressors();
        for (const auto& codec : codecs)
        {
            if (codec.name != options.method)
                continue;
            const auto levels = codec.levels();
            switch (intent)
            {
                case Intent::Fast: options.level = levels.fast; break;
                case Intent::FastDecompress: options.level = levels.fastDecode; break;
                case Intent::Maximum: options.level = levels.maximum; break;
                default: options.level = levels.balanced; break;
            }
            break;
        }
        return options;
    }

    InputScan scanInputs(const std::vector<std::string>& inputs, const IndexCallback& callback)
    {
        const hbs::Inputs result = hbs::gatherInputs(inputs, [&] (const hbs::Inputs&, u64 current, u64 total)
        {
            if (callback)
                callback(current, total);
        });

        InputScan scan;
        scan.files = result.files.size();
        scan.folders = result.folders.size();
        scan.bytes = result.bytes;
        if (callback)
            callback(scan.files, scan.files);
        return scan;
    }

    void compressArchive(const std::vector<std::string>& inputs,
                         const std::string& archive,
                         const CompressOptions& requested,
                         Progress& progress)
    {
        auto options = requested;
        options.level = options.levels().clamp(options.level);
        if (options.storesOnly())
        {
            options.method = "none";
            options.store_threshold = 0;
        }
        progress.setArchive(archive);
        progress.setMethod(options.method, options.level);

        if (options.format != OutputFormat::Hbs)
            return archive::write(inputs, archive, options, progress);

        hbs::WriteOptions write_options;
        write_options.method = options.method;
        write_options.level = options.level;
        write_options.store_threshold = options.keep_raw ? options.store_threshold : 100;
        if (options.verify_write)
        {
            write_options.verifyWrite = [&](u64 done, u64 total)
            {
                progress.readback(done, total);
                return !progress.cancelled();
            };
        }
        write_options.isStored = [&] (const std::string& filename, u64)
        {
            return options.keep_raw && isStoreFormat(filename);
        };

        ProgressObserver observer(progress);
        auto review = [&](const SourceChanges& changes)
        {
            return progress.reviewChanges(changes);
        };
        const hbs::WriteResult result = hbs::writeArchive(archive, inputs, write_options, &observer, review);

        progress.setTimes(result.gather_ms, result.write_ms);
        progress.setBytesOut(result.bytes_out);
        progress.finish(Phase::Done, fmt::format("Compressed {} → {} ({:.1f}%)",
            formatBytes(result.bytes_in),
            formatBytes(result.bytes_out),
            result.bytes_in ? result.bytes_out * 100.0 / result.bytes_in : 0.0));
    }
}
