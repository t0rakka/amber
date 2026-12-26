/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#pragma once

#include "inspect.hpp"

#include <mango/mango.hpp>
#include <atomic>
#include <array>
#include <mutex>
#include <condition_variable>
#include <memory>
#include <string>
#include <vector>

namespace amber
{
    using mango::u32;
    using mango::u64;
    using mango::s64;

    enum class Phase
    {
        Idle,
        Scanning,
        Planning,
        Compressing,
        Indexing,
        Extracting,
        Verifying,
        Done,
        Failed,
        Cancelled,
    };

    enum class BlockKind
    {
        Large,
        SplitPart,
        SmallMerge,
        StoreRaw,
        Folder,
    };

    enum class BlockState
    {
        Pending,
        Reading,
        Compressing,
        Writing,
        Done,
        Stored,
        Fused,
    };

    struct WorkerView
    {
        int id = 0;
        bool busy = false;
        size_t block_index = 0;
        std::string label;
        u64 started_ms = 0;
        float utilization = 0;
    };

    struct BlockView
    {
        BlockKind kind = BlockKind::Large;
        BlockState state = BlockState::Pending;
        u64 uncompressed = 0;
        u64 compressed = 0;
        size_t file_count = 0;
        u32 part_index = 0;
        u32 part_count = 1;
    };

    struct SmallFill
    {
        size_t block_index = 0;
        u64 bytes = 0;
        u64 capacity = 0;
        size_t files = 0;
    };

    using SourceChanges = std::vector<mango::filesystem::hbs::SourceChange>;

    struct ProgressSnapshot
    {
        Phase phase = Phase::Idle;
        std::string message;
        std::string error;
        std::shared_ptr<const SourceChanges> changes;
        size_t accepted_changes = 0;
        std::string archive;
        std::string method;
        int level = 6;

        u64 files = 0;
        u64 folders = 0;
        u64 bytes_in = 0;
        u64 bytes_out = 0;
        u64 bytes_done = 0;
        u64 input_consumed = 0; // Includes HBS work pending a storage decision.
        u64 limited_since = 0;
        u64 last_input_ms = 0;
        u64 elapsed_ms = 0;
        u64 scan_ms = 0;
        u64 compress_ms = 0;
        u64 readback_done = 0;
        u64 readback_ms = 0;
        bool readback_started = false;

        double ratio = 1.0;
        double speed_mbs = 0;
        double eta_s = 0;
        double fraction = 0;

        size_t blocks_total = 0;
        size_t blocks_done = 0;
        size_t merged_blocks = 0;
        size_t split_blocks = 0;
        size_t store_blocks = 0;
        size_t compressed_blocks = 0;
        size_t stored_after_compress = 0;
        size_t small_files = 0;
        u64 small_file_bytes = 0;
        size_t large_files = 0;
        size_t large_file_blocks = 0;
        size_t stored_files = 0;
        u64 stored_bytes = 0;
        size_t mmap_files = 0;
        size_t workers = 0;

        std::vector<WorkerView> worker_views;
        // Fixed-size samples keep frame snapshots independent of archive size.
        std::array<float, 32> recent_ratios {};
        size_t ratio_count = 0;
        std::array<BlockState, 128> activity {};
        size_t activity_count = 0;
        SmallFill last_fill {};
        std::vector<float> utilization;
        VerifyReport verify;
    };

    class Progress
    {
    public:
        void reset();
        void setPhase(Phase phase, std::string message = {});
        void setError(std::string error);
        void setArchive(std::string archive);
        void setLimited(bool limited);
        void setMethod(std::string method, int level);
        void setScan(u64 files, u64 folders, u64 bytes, u64 scan_ms);
        void setLayout(std::vector<BlockView> blocks, std::vector<SmallFill> fills,
                       size_t merged, size_t split, size_t store, size_t small_files, u64 small_bytes);
        void setPlanStats(size_t large_files, size_t large_file_blocks,
                          size_t stored_files, u64 stored_bytes, size_t mmap_files);
        void beginWorkers(size_t count);
        int acquireWorker(size_t block_index, std::string label);
        void releaseWorker(int slot);
        void setBlockState(size_t index, BlockState state);
        void advanceInput(u64 bytes);
        void setWritten(u64 input, u64 payload);
        void completeBlock(size_t index, u64 uncompressed, u64 compressed, BlockState state);
        void addBytesOut(u64 bytes);
        void setBytesOut(u64 bytes);
        void setExtract(u64 done, u64 total);
        void finishRead(bool extract, std::string destination);
        ProgressSnapshot takeResult();
        void readback(u64 done, u64 total);
        void setTimes(u64 scan_ms, u64 compress_ms);
        void setUtilization(std::vector<float> values);
        void setVerifyReport(VerifyReport report);
        void finish(Phase phase, std::string message);

        ProgressSnapshot snapshot() const;
        bool cancelled() const { return m_cancel.load(std::memory_order_relaxed); }
        void cancel();
        bool reviewChanges(const SourceChanges& changes);
        void acceptChanges();

    private:
        mutable std::mutex m_mutex;
        ProgressSnapshot m_state;
        std::condition_variable m_decision;
        std::vector<BlockView> m_blocks;
        std::vector<SmallFill> m_fills;
        void noteBlock(size_t index, BlockState state);
        std::atomic<bool> m_cancel { false };
        u64 m_started_ms = 0;
        u64 m_readback_start = 0;
        bool m_frozen = false;
    };

    const char* phaseName(Phase phase);
    std::string formatBytes(u64 bytes);
    std::string formatDuration(u64 ms);
}
