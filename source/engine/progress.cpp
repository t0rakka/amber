/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#include "progress.hpp"

#include <algorithm>
#include <cmath>
#include <fmt/format.h>

namespace amber
{
    const char* phaseName(Phase phase)
    {
        switch (phase)
        {
            case Phase::Idle: return "Idle";
            case Phase::Scanning: return "Scanning";
            case Phase::Planning: return "Planning";
            case Phase::Compressing: return "Compressing";
            case Phase::Indexing: return "Indexing";
            case Phase::Extracting: return "Extracting";
            case Phase::Verifying: return "Verifying";
            case Phase::Done: return "Done";
            case Phase::Failed: return "Failed";
            case Phase::Cancelled: return "Cancelled";
        }
        return "Idle";
    }

    std::string formatBytes(u64 bytes)
    {
        constexpr double KB = 1024.0;
        constexpr double MB = KB * 1024.0;
        constexpr double GB = MB * 1024.0;

        if (bytes >= u64(GB))
            return fmt::format("{:.2f} GB", bytes / GB);
        if (bytes >= u64(MB))
            return fmt::format("{:.1f} MB", bytes / MB);
        if (bytes >= u64(KB))
            return fmt::format("{:.1f} KB", bytes / KB);
        return fmt::format("{} B", bytes);
    }

    std::string formatDuration(u64 ms)
    {
        if (ms < 1000)
            return fmt::format("{} ms", ms);
        const double seconds = ms / 1000.0;
        if (seconds < 60.0)
            return fmt::format("{:.1f} s", seconds);
        const int minutes = int(seconds / 60.0);
        const double remain = seconds - minutes * 60.0;
        return fmt::format("{}:{:04.1f}", minutes, remain);
    }

    void Progress::cancel()
    {
        std::lock_guard lock(m_mutex);
        m_cancel.store(true, std::memory_order_relaxed);
        if (!m_frozen)
            m_state.message = "Cancelling";
        m_decision.notify_one();
    }

    void Progress::acceptChanges()
    {
        std::lock_guard lock(m_mutex);
        if (m_state.changes && !cancelled())
        {
            m_state.accepted_changes = m_state.changes->size();
            m_decision.notify_one();
        }
    }

    bool Progress::reviewChanges(const SourceChanges& changes)
    {
        std::unique_lock lock(m_mutex);
        const auto start = mango::Time::ms();
        m_state.changes = std::make_shared<const SourceChanges>(changes);
        m_state.elapsed_ms = start - m_started_ms;
        m_frozen = true;
        m_decision.wait(lock, [&] { return cancelled() || m_state.accepted_changes; });
        m_state.changes.reset();
        m_started_ms += mango::Time::ms() - start;
        m_frozen = false;
        return !cancelled();
    }

    void Progress::reset()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_state = {};
        m_blocks.clear();
        m_fills.clear();
        m_cancel.store(false, std::memory_order_relaxed);
        m_started_ms = mango::Time::ms();
        m_frozen = false;
        m_state.phase = Phase::Idle;
    }

    void Progress::setPhase(Phase phase, std::string message)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_state.phase = phase;
        if (phase == Phase::Compressing)
            m_state.last_input_ms = mango::Time::ms() - m_started_ms;
        if (!message.empty())
            m_state.message = std::move(message);
        if (!m_frozen)
            m_state.elapsed_ms = mango::Time::ms() - m_started_ms;
    }

    void Progress::setError(std::string error)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_state.phase = Phase::Failed;
        m_state.error = std::move(error);
        m_state.message = m_state.error;
        m_state.elapsed_ms = mango::Time::ms() - m_started_ms;
        m_frozen = true;
    }

    void Progress::setArchive(std::string archive)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_state.archive = std::move(archive);
    }

    void Progress::setLimited(bool limited)
    {
        std::lock_guard lock(m_mutex);
        if (!limited)
            m_state.limited_since = 0;
        else if (!m_state.limited_since)
            m_state.limited_since = 1 + mango::Time::ms() - m_started_ms;
    }

    void Progress::setMethod(std::string method, int level)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_state.method = std::move(method);
        m_state.level = level;
    }

    void Progress::setScan(u64 files, u64 folders, u64 bytes, u64 scan_ms)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_state.files = files;
        m_state.folders = folders;
        m_state.bytes_in = bytes;
        m_state.scan_ms = scan_ms;
        m_state.elapsed_ms = mango::Time::ms() - m_started_ms;
    }

    void Progress::setLayout(std::vector<BlockView> blocks, std::vector<SmallFill> fills,
                             size_t merged, size_t split, size_t store, size_t small_files, u64 small_bytes)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_blocks = std::move(blocks);
        m_fills = std::move(fills);
        m_state.blocks_total = m_blocks.size();
        m_state.activity_count = std::min(m_blocks.size(), m_state.activity.size());
        m_state.blocks_done = 0;
        m_state.merged_blocks = merged;
        m_state.split_blocks = split;
        m_state.store_blocks = store;
        m_state.small_files = small_files;
        m_state.small_file_bytes = small_bytes;
        if (!m_frozen)
            m_state.elapsed_ms = mango::Time::ms() - m_started_ms;
    }

    void Progress::setPlanStats(size_t large_files, size_t large_file_blocks,
                                size_t stored_files, u64 stored_bytes, size_t mmap_files)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_state.large_files = large_files;
        m_state.large_file_blocks = large_file_blocks;
        m_state.stored_files = stored_files;
        m_state.stored_bytes = stored_bytes;
        m_state.mmap_files = mmap_files;
    }

    void Progress::beginWorkers(size_t count)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_state.workers = count;
        m_state.worker_views.assign(count, {});
        for (size_t i = 0; i < count; ++i)
            m_state.worker_views[i].id = int(i);
        m_state.bytes_done = 0;
        m_state.fraction = 0;
    }

    int Progress::acquireWorker(size_t block_index, std::string label)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (size_t i = 0; i < m_state.worker_views.size(); ++i)
        {
            WorkerView& worker = m_state.worker_views[i];
            if (!worker.busy)
            {
                worker.busy = true;
                worker.block_index = block_index;
                worker.label = std::move(label);
                worker.started_ms = mango::Time::ms();
                return int(i);
            }
        }

        WorkerView extra;
        extra.id = int(m_state.worker_views.size());
        extra.busy = true;
        extra.block_index = block_index;
        extra.label = std::move(label);
        extra.started_ms = mango::Time::ms();
        m_state.worker_views.push_back(std::move(extra));
        m_state.workers = m_state.worker_views.size();
        return int(m_state.worker_views.size() - 1);
    }

    void Progress::releaseWorker(int slot)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (slot < 0 || size_t(slot) >= m_state.worker_views.size())
            return;
        WorkerView& worker = m_state.worker_views[size_t(slot)];
        worker.busy = false;
        worker.label.clear();
    }

    void Progress::setBlockState(size_t index, BlockState state)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        noteBlock(index, state);
    }

    void Progress::noteBlock(size_t index, BlockState state)
    {
        if (index >= m_blocks.size())
            return;
        auto& block = m_blocks[index];
        block.state = state;
        m_state.activity[index * m_state.activity_count / m_blocks.size()] = state;
        if (block.kind == BlockKind::SmallMerge)
        {
            auto it = std::lower_bound(m_fills.begin(), m_fills.end(), index,
                [](const SmallFill& fill, size_t i) { return fill.block_index < i; });
            if (it != m_fills.end() && it->block_index == index)
                m_state.last_fill = *it;
        }
    }

    void Progress::completeBlock(size_t index, u64 uncompressed, u64 compressed, BlockState state)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (index < m_blocks.size())
        {
            BlockView& block = m_blocks[index];
            noteBlock(index, state);
            if (uncompressed && state != BlockState::Fused)
            {
                const float ratio = state == BlockState::Stored ? 1.0f : float(compressed) / uncompressed;
                m_state.recent_ratios[m_state.ratio_count++ % m_state.recent_ratios.size()] = std::min(1.0f, ratio);
            }
            block.uncompressed = uncompressed;
            block.compressed = compressed;
            if (state == BlockState::Done)
                ++m_state.compressed_blocks;
            if (state == BlockState::Stored)
                ++m_state.stored_after_compress;
        }

        ++m_state.blocks_done;
        // Reader and writer report bytes separately. Fused blocks can
        // represent hundreds of MiB already counted by the progress callback.
    }

    void Progress::advanceInput(u64 bytes)
    {
        std::lock_guard lock(m_mutex);
        m_state.input_consumed += bytes;
    }

    void Progress::setWritten(u64 input, u64 payload)
    {
        std::lock_guard lock(m_mutex);
        if (input > m_state.bytes_done)
            m_state.last_input_ms = mango::Time::ms() - m_started_ms;
        m_state.bytes_done = input;
        m_state.bytes_out = payload;

        const u64 total = std::max<u64>(1, m_state.bytes_in);
        m_state.fraction = std::min(1.0, double(m_state.bytes_done) / double(total));
        m_state.ratio = m_state.bytes_done ? double(m_state.bytes_out) / double(m_state.bytes_done) : 1.0;
        m_state.elapsed_ms = mango::Time::ms() - m_started_ms;
        if (m_state.elapsed_ms > 0)
            m_state.speed_mbs = (m_state.bytes_done / 1024.0 / 1024.0) / (m_state.elapsed_ms / 1000.0);
        if (m_state.bytes_done > 0 && m_state.bytes_done < m_state.bytes_in && m_state.speed_mbs > 0)
            m_state.eta_s = ((m_state.bytes_in - m_state.bytes_done) / 1024.0 / 1024.0) / m_state.speed_mbs;
        else
            m_state.eta_s = 0;
    }

    void Progress::addBytesOut(u64 bytes)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_state.bytes_out += bytes;
    }

    void Progress::setBytesOut(u64 bytes)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_state.bytes_out = bytes;
        if (m_state.bytes_in)
            m_state.ratio = double(bytes) / double(m_state.bytes_in);
    }

    void Progress::setExtract(u64 done, u64 total)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_state.bytes_done = done;
        m_state.bytes_in = total;
        m_state.fraction = total ? double(done) / double(total) : 1.0;
        m_state.elapsed_ms = mango::Time::ms() - m_started_ms;
        if (m_state.elapsed_ms > 0)
            m_state.speed_mbs = (done / 1024.0 / 1024.0) / (m_state.elapsed_ms / 1000.0);
        if (done > 0 && done < total && m_state.speed_mbs > 0)
            m_state.eta_s = ((total - done) / 1024.0 / 1024.0) / m_state.speed_mbs;
        else
            m_state.eta_s = 0;
    }

    void Progress::readback(u64 done, u64 total)
    {
        std::lock_guard lock(m_mutex);
        const u64 now = mango::Time::ms();
        if (!done)
        {
            m_readback_start = now;
            m_state.readback_started = true;
            m_state.phase = Phase::Verifying;
            m_state.message = "Verifying written archive";
            m_state.bytes_out = total;
        }
        m_state.readback_ms = now - m_readback_start;
        m_state.readback_done = done;
        m_state.fraction = total ? double(done) / total : 1.0;
        m_state.speed_mbs = m_state.readback_ms ? done * 1000.0 / (1048576.0 * m_state.readback_ms) : 0;
        m_state.eta_s = done ? (total - done) * double(m_state.readback_ms) / (1000.0 * done) : 0;
    }

    void Progress::setTimes(u64 scan_ms, u64 compress_ms)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_state.scan_ms = scan_ms;
        m_state.compress_ms = compress_ms;
    }

    void Progress::setVerifyReport(VerifyReport report)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_state.verify = std::move(report);
    }

    void Progress::setUtilization(std::vector<float> values)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_state.utilization = std::move(values);
        for (size_t i = 0; i < m_state.worker_views.size() && i < m_state.utilization.size(); ++i)
            m_state.worker_views[i].utilization = m_state.utilization[i];
    }

    void Progress::finish(Phase phase, std::string message)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_state.phase = phase;
        m_state.message = std::move(message);
        m_state.fraction = (phase == Phase::Done) ? 1.0 : m_state.fraction;
        m_state.eta_s = 0;
        m_state.elapsed_ms = mango::Time::ms() - m_started_ms;
        m_frozen = true;
        for (WorkerView& worker : m_state.worker_views)
            worker.busy = false;
    }

    void Progress::finishRead(bool extract, std::string destination)
    {
        // Called by the job thread after the reader has joined its workers.
        const auto& report = m_state.verify;
        if (report.fast)
        {
            if (report.errors)
                finish(Phase::Failed, fmt::format("Damaged blocks: {}    Files at risk: {}", report.errors, report.affected));
            else if (!report.payload_match)
                finish(Phase::Failed, "Payload CRC32C mismatch outside the stored blocks.");
            else
                finish(Phase::Done, "Stored bytes verified");
        }
        else if (report.errors)
            finish(Phase::Failed, fmt::format("{} checksum errors", report.errors));
        else if (extract)
            finish(Phase::Done, "Extracted to " + destination);
        else if (!report.checked)
            finish(Phase::Done, "Read complete. No checksums available.");
        else
            finish(Phase::Done, fmt::format("{} files verified", report.checked));
    }

    ProgressSnapshot Progress::takeResult()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_blocks = std::vector<BlockView>();
        m_fills = std::vector<SmallFill>();
        return std::move(m_state);
    }

    ProgressSnapshot Progress::snapshot() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        ProgressSnapshot copy = m_state;
        if (!m_frozen)
            copy.elapsed_ms = mango::Time::ms() - m_started_ms;
        return copy;
    }
}
