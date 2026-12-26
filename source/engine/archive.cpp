// Amber archive writers. Copyright (C) 2026 Twilight Finland 3D Oy Ltd.
#include "archive.hpp"
#include "formats.hpp"
#include <mango/core/compress.hpp>
#include <mango/core/string.hpp>
#include <mango/core/thread.hpp>
#include <mango/filesystem/hbs.hpp>
#include <fmt/format.h>
#include <filesystem>
#include <atomic>
#include <cstring>
#include <mutex>
#include <algorithm>
#include <unordered_set>

namespace amber::archive
{
    namespace fs = std::filesystem;
    namespace hbs = mango::filesystem::hbs;
    using namespace mango;

    static fs::path nativePath(const std::string& path)
    {
#ifdef _WIN32
        return fs::path(utf16_from_utf8(path));
#else
        return fs::path(path);
#endif
    }

    void Output::put(Bytes data)
    {
        if (data.empty())
            return;
        file.write(reinterpret_cast<const char*>(data.data()), data.size());
        if (verify)
            checksum = crc32c(checksum, {data.data(), data.size()});
        position += data.size();
    }

    static void check(Progress& progress)
    {
        if (progress.cancelled())
            MANGO_EXCEPTION("Cancelled.");
    }

    // Cancellation polling must not change the streaming threshold or
    // the number of encoder threads assigned to medium LZMA2 inputs.
    static constexpr size_t ioChunk = 256 << 10;
    static constexpr size_t schedulingChunk = 4 << 20;
    static constexpr u64 fileLimit = 1ull << 30;

    static void verifyOutput(const fs::path& path, const Output& out, Progress& progress)
    {
        progress.readback(0, out.position);
        if (fs::file_size(path) != out.position)
            MANGO_EXCEPTION("Archive size changed during readback.");
        std::ifstream input(path, std::ios::binary);
        input.exceptions(std::ios::badbit | std::ios::failbit);
        std::vector<u8> buffer(ioChunk);
        u32 sum = 0;
        for (u64 pos = 0; pos < out.position;)
        {
            check(progress);
            size_t n = std::min<u64>(ioChunk, out.position - pos);
            input.read(reinterpret_cast<char*>(buffer.data()), n);
            sum = crc32c(sum, {buffer.data(), n});
            pos += n;
            progress.readback(pos, out.position);
        }
        if (sum != out.checksum)
            MANGO_EXCEPTION("Written archive CRC mismatch.");
    }

    struct Meter
    {
        Progress& progress;
        std::mutex mutex;
        u64 processed = 0;
        u64 packed = 0;

        void advance(u64 input, u64 output)
        {
            // Progress-only callbacks are useful even with no output bytes.
            // Never take the archive writer lock to publish worker activity.
            if (!input && !output)
                return;
            std::lock_guard lock(mutex);
            processed += input;
            packed += output;
            progress.setWritten(processed, packed);
        }
    };

    // Called with exclusive access to the archive when streaming directly.
    // In that case the output stays contiguous until the file is complete.
    static void encode(Entry& e, std::vector<u8>& data, Output* direct,
                       const Compressor& codec, const CompressOptions& options, Meter& meter, unsigned threads)
    {
        ConstMemory source(data.data(), data.size());
        const bool wrapped = codec.method == Compressor::ZLIB;
        const size_t prefix = wrapped ? 2 : codec.method == Compressor::LZMA ? 5 :
                              codec.method == Compressor::LZMA2 ? 1 : 0;
        const size_t suffix = wrapped ? 4 : 0;
        const u64 threshold = options.keep_raw ? e.size * options.store_threshold / 100 : UINT64_MAX;
        const u32 checkpoint = direct ? direct->checksum : 0;
        std::vector<u8> compressed;
        u64 processed = 0;
        u64 emitted = 0;
        bool fallback = false;

        auto commit = [&](ConstMemory bytes, size_t consumed)
        {
            check(meter.progress);
            Bytes span(bytes.address, bytes.size);
            // Capture Mango's properties separately for the 7z coder record.
            // ZIP method 8 strips the RFC 1950 header and Adler-32 trailer.
            if (e.properties.size() < prefix)
            {
                size_t n = std::min(prefix - e.properties.size(), span.size());
                if (n)
                    e.properties.append(span.first(n));
                span = span.subspan(n);
            }
            if (emitted + span.size() > threshold + (options.keep_raw ? suffix : 0))
            {
                fallback = true;
                return false;
            }
            // Publish input before any potentially blocking output I/O.
            if (consumed > processed)
                meter.advance(consumed - processed, 0);
            processed = consumed;
            if (!span.empty())
            {
                if (direct)
                    direct->put(span);
                else
                    compressed.insert(compressed.end(), span.begin(), span.end());
            }
            // The final four bytes of zlib output are never part of the ZIP.
            const auto payload = [&](u64 n) { return n > suffix ? n - suffix : 0; };
            meter.advance(0, payload(emitted + span.size()) - payload(emitted));
            emitted += span.size();
            return true;
        };

        if (codec.supportsIncrementalOutput())
        {
            auto status = codec.compressChunks(source, commit, options.level, 128 << 10, threads);
            if (!status.success && !fallback)
                MANGO_EXCEPTION("{}: {}", e.name, status.info);
        }
        else
        {
            // Whole-buffer encoders cannot report progress earlier. Avoid an
            // extra temporary and copy through the callback adapter.
            compressed.resize(codec.bound(e.size));
            auto status = codec.compress({compressed.data(), compressed.size()}, source, options.level);
            if (!status.success || status.size <= prefix + suffix || status.size > compressed.size())
                MANGO_EXCEPTION("{}: invalid compressed data {}", e.name, status.info);
            if (prefix)
            {
                e.properties.append({compressed.data(), prefix});
                compressed.erase(compressed.begin(), compressed.begin() + prefix);
            }
            compressed.resize(status.size - prefix);
            emitted = compressed.size();
            fallback = emitted - suffix > threshold;
            if (!fallback)
                meter.advance(e.size, emitted - suffix);
        }

        if (fallback)
        {
            // Once emitted bytes exceed the whole-file limit, compression can
            // never recover. The replacement is longer than the speculative
            // prefix, so no truncation of the partial archive is necessary.
            if (direct)
            {
                direct->file.seekp(e.offset);
                direct->position = e.offset;
                direct->checksum = checkpoint;
            }
            e.properties.clear();
            const u64 counted = codec.supportsIncrementalOutput() ? emitted - std::min<u64>(emitted, suffix) : 0;
            meter.advance(e.size - processed, e.size - counted);
            return;
        }
        if (emitted <= suffix || e.properties.size() != prefix)
            MANGO_EXCEPTION("Incomplete compressed stream for {}", e.name);
        if (wrapped)
        {
            const auto& header = e.properties;
            if ((header[0] & 15) != 8 || (header[1] & 32) || (header[0] * 256 + header[1]) % 31)
                MANGO_EXCEPTION("Invalid zlib header for {}", e.name);
            e.properties.clear();
        }
        e.compressed = true;
        e.packed = emitted - suffix;
        if (!direct)
        {
            compressed.resize(e.packed);
            data.swap(compressed);
        }
    }

    // Large files bypass whole-file codecs. ZIP needs the CRC before the
    // payload, so compare both passes before allowing a source-change pardon.
    static void storeLarge(Output& out, Entry& e, const std::string& path,
                           bool zip, Meter& meter)
    {
        std::ifstream input(nativePath(path), std::ios::binary);
        std::vector<u8> buffer(ioChunk);
        auto stream = [&](bool write)
        {
            u32 crc = 0;
            for (u64 pos = 0; pos < e.size;)
            {
                check(meter.progress);
                size_t n = std::min<u64>(ioChunk, e.size - pos);
                if (!input.read(reinterpret_cast<char*>(buffer.data()), n))
                    MANGO_EXCEPTION("Cannot read {}", path);
                crc = crc32(crc, {buffer.data(), n});
                pos += n;
                if (write)
                {
                    out.put({buffer.data(), n});
                    meter.advance(n, n);
                }
            }
            return crc;
        };
        if (zip)
        {
            e.crc = stream(false);
            zipLocal(out, e);
            input.seekg(0);
        }
        u32 sum = stream(true);
        if (zip && e.crc != sum)
            MANGO_EXCEPTION("File changed between CRC and write: {}", path);
        e.crc = sum;
    }

    static bool gitPack(std::string_view name)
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

    static bool looksPacked(const Compressor& probe, ConstMemory data)
    {
        // Opaque inputs such as Git LFS objects have no useful extension.
        // Require near-zero savings in every sample. Mixed samples and failed
        // probes go through the requested encoder and its exact size check.
        constexpr size_t window = 128 << 10;
        if (!probe.compress || data.size < window)
            return false;
        // Long repeating tiles can look random in an isolated window.
        if (data.size >= 2 * window && !std::memcmp(data.address, data.address + data.size / 2, 4096))
            return false;
        Buffer scratch(probe.bound(window));
        const size_t last = data.size - window;
        for (size_t offset : {size_t(0), last / 2, last})
        {
            auto result = probe.compress(scratch, {data.address + offset, window}, probe.levels().fast);
            if (!result.success || result.size < window * 995 / 1000)
                return false;
            if (last < 2)
                break;
        }
        return true;
    }

    void write(const std::vector<std::string>& inputs, const std::string& path,
               const CompressOptions& options, Progress& progress)
    {
        const bool zip = options.format == OutputFormat::Zip;
        const auto& method = options.method;
        if (!supportsCodec(options.format, method))
            MANGO_EXCEPTION("Unsupported archive codec: {}", method);
        const auto codec = getCompressor(method);
        const u64 start = Time::ms();
        progress.setPhase(Phase::Scanning, "Scanning files");
        auto tree = hbs::gatherInputs(inputs, [&](const auto& scan, u64, u64)
        {
            check(progress);
            progress.setScan(scan.files.size(), scan.folders.size(), scan.bytes, Time::ms() - start);
        });
        const bool threaded = options.supportsSingleFileMode();
        const bool serial = threaded && options.one_file;
        const bool screen = threaded && options.keep_raw && options.store_threshold <= 95;
        Compressor probe;
        if (screen)
        {
            for (const auto& candidate : getCompressors())
                if (candidate.method == Compressor::ZSTD)
                    probe = candidate;
        }
        const size_t cores = std::clamp(ThreadPool::getInstance().size(), 1, 32);
        const size_t lanes = threaded ? std::min<size_t>(32, cores + cores / 2) :
                             zip ? 8 : std::min<size_t>(16, cores);
        const u64 batchLimit = threaded ? 256ull << 20 : 128ull << 20;
        if (threaded)
            progress.setPhase(Phase::Planning, "Planning compression");

        std::vector<Entry> entries;
        std::unordered_set<std::string> seen;
        std::vector<fs::file_time_type> times;
        auto add = [&](std::string name, bool directory, u64 size)
        {
            if (directory && name.ends_with('/'))
                name.pop_back();
            if (name.empty() || name.front() == '/' || name.find_first_of("\\:") != std::string::npos ||
                ("/" + name + "/").find("/../") != std::string::npos ||
                !is_utf8(name) || !seen.insert(name).second)
                MANGO_EXCEPTION("Invalid or duplicate archive path: {}", name);
            if (directory)
                name += '/';
            if (zip && name.size() > UINT16_MAX)
                MANGO_EXCEPTION("ZIP filename too long: {}", name);
            entries.push_back({std::move(name), directory, size, size});
        };
        for (const auto& dir : tree.folders)
            add(dir, true, 0);
        for (const auto& file : tree.files)
        {
            check(progress);
            add(file.name, false, file.size);
            times.push_back(fs::last_write_time(nativePath(file.source)));
#ifdef _MSC_VER
            auto modified = std::chrono::clock_cast<std::chrono::system_clock>(times.back());
#else
            auto modified = fs::file_time_type::clock::to_sys(times.back());
#endif
            entries.back().modified = std::chrono::time_point_cast<std::chrono::system_clock::duration>(modified);
        }
        // Preserve the input indices for timestamps and change review. Only
        // the work lists are reordered. The 7z index follows physical offsets.
        struct Work
        {
            size_t index;
            u64 size;
            unsigned threads;
            bool store;
        };
        std::vector<Work> streams, copies, buffered;
        for (size_t i = 0; i < tree.files.size(); ++i)
        {
            check(progress);
            const auto& file = tree.files[i];
            const bool store = !file.size || file.size > fileLimit || method == "none" ||
                               (options.keep_raw && isStoreFormat(file.name)) || (screen && gitPack(file.name));
            const bool large = file.size >= (16ull << 20);
            size_t threads = 1;
            if (threaded && !store && file.size >= (2ull << 20))
            {
                const size_t block = serial || large || tree.files.size() == 1 ? 1 << 20 : 8 << 20;
                threads = method == "lzma" ? 2 : std::max<size_t>(2, (file.size + block - 1) / block);
            }
            const Work job {i, file.size, unsigned(std::min(threads, cores)), store};
            if (serial || tree.files.size() == 1)
                streams.push_back(job);
            else if (store && (file.size > fileLimit || (!zip && file.size >= schedulingChunk)))
                copies.push_back(job);
            else if (file.size >= batchLimit || (large && method == "lzma2" && !store))
                streams.push_back(job);
            else
                buffered.push_back(job);
        }
        if (threaded && !serial)
        {
            // Several medium LZMA2 inputs can share the CPU more effectively
            // than a succession of short exclusive streams. A lone stream
            // still gets the full encoder budget and can write directly.
            constexpr u64 mediumLimit = 64ull << 20;
            if (method == "lzma2" && cores >= 4 &&
                std::count_if(streams.begin(), streams.end(),
                              [](const Work& w) { return w.size < mediumLimit; }) > 1)
            {
                auto split = std::stable_partition(streams.begin(), streams.end(),
                                            [](const Work& w) { return w.size >= mediumLimit; });
                for (auto it = split; it != streams.end(); ++it)
                {
                    it->threads = unsigned(std::min<size_t>(cores / 2, (it->size + schedulingChunk - 1) / schedulingChunk));
                    buffered.push_back(*it);
                }
                streams.erase(split, streams.end());
            }
            // Within a job the codec and level are constant. Input size is
            // the cost estimate, with known copies last in the worker list.
            auto earlier = [](const Work& a, const Work& b)
            {
                return a.store != b.store ? !a.store : a.size > b.size;
            };
            std::stable_sort(streams.begin(), streams.end(), earlier);
            std::stable_sort(copies.begin(), copies.end(), earlier);
            std::stable_sort(buffered.begin(), buffered.end(), earlier);
        }

        const u64 ready = Time::ms();
        progress.setScan(tree.files.size(), tree.folders.size(), tree.bytes, ready - start);
        progress.setPhase(Phase::Compressing, "Compressing files");

        const auto dest = nativePath(path);
        const auto staging = nativePath(path + ".partial");
        const auto temp = staging / "archive";
        if (!fs::create_directory(staging))
            MANGO_EXCEPTION("Partial output already exists: {}", path);
        struct Cleanup
        {
            fs::path file;
            ~Cleanup()
            {
                std::error_code ec;
                fs::remove(file, ec);
                fs::remove(file.parent_path(), ec);
            }
        } cleanup {temp};
        Output out;
        out.file.exceptions(std::ios::failbit | std::ios::badbit);
        out.file.open(temp, std::ios::binary);
        out.verify = options.verify_write;
        if (zip)
        {
            for (size_t i = 0; i < tree.folders.size(); ++i)
            {
                entries[i].offset = out.position;
                zipLocal(out, entries[i]);
            }
        }
        else
        {
            out.position = 32;
            out.file.seekp(32);
        }

        Meter meter {progress};
        auto append = [&](const Work& job, Bytes data)
        {
            check(progress);
            auto& e = entries[tree.folders.size() + job.index];
            e.offset = out.position;
            if (zip)
                zipLocal(out, e);
            out.put(data);
        };

        // Only the archive thread receives a destination. CRC calculations
        // can steal pool tasks, so a worker must never wait for the writer
        // or a scheduler slot while that thread is waiting for its CRC.
        auto process = [&](const Work& job, std::vector<u8>& data, bool foreground)
        {
            check(progress);
            auto& e = entries[tree.folders.size() + job.index];
            const auto& source = tree.files[job.index].source;
            if (foreground && job.store && (e.size > fileLimit || (!zip && e.size >= schedulingChunk)))
            {
                e.offset = out.position;
                storeLarge(out, e, source, zip, meter);
                return;
            }

            data.resize(e.size);
            std::ifstream input(nativePath(source), std::ios::binary);
            if (!input)
                MANGO_EXCEPTION("Cannot read {}", source);
            for (u64 pos = 0; pos < e.size;)
            {
                check(progress);
                const size_t n = size_t(std::min<u64>(ioChunk, e.size - pos));
                if (!input.read(reinterpret_cast<char*>(data.data() + pos), n))
                    MANGO_EXCEPTION("Cannot read {}", source);
                pos += n;
            }
            e.crc = crc32(0, {data.data(), data.size()});

            if (!job.store && !looksPacked(probe, {data.data(), data.size()}))
            {
                const bool direct = foreground && !zip && codec.supportsIncrementalOutput();
                if (direct)
                    e.offset = out.position;
                encode(e, data, direct ? &out : nullptr, codec, options, meter, job.threads);
                if (direct && e.compressed)
                    return;
            }
            else
                meter.advance(e.size, e.size);

            if (foreground)
                append(job, data);
        };

        size_t encoded = 0, copied = 0, next = 0;
        ConcurrentQueue queue;
        while (encoded < streams.size() || copied < copies.size() || next < buffered.size())
        {
            check(progress);
            // Alternate CPU-heavy streams with cheap raw transfers. During a
            // copy almost the entire thread budget is available to encoders.
            const Work* front = nullptr;
            if (encoded < streams.size() && (copied == copies.size() || encoded <= copied))
                front = &streams[encoded++];
            else if (copied < copies.size())
                front = &copies[copied++];

            const size_t slots = lanes - (front ? front->threads : 0);
            // Raw streams use a fixed-size copy buffer. Reserve the full
            // input budget for useful work while the writer is occupied.
            const u64 budget = !front || front->store ? batchLimit :
                std::min<u64>(32ull << 20, front->size / 2);
            const size_t first = next;
            u64 bytes = 0;
            while (next < buffered.size() && next - first < 512 &&
                   buffered[next].threads <= slots && buffered[next].size <= budget - bytes)
            {
                bytes += buffered[next++].size;
            }

            // Thread costs decrease through the sorted list. The most
            // expensive simultaneous set is therefore the first one.
            const size_t count = next - first;
            size_t workers = 0, cost = 0;
            while (workers < count && cost + buffered[first + workers].threads <= slots)
                cost += buffered[first + workers++].threads;
            if (threaded)
                progress.setLimited(cost + (front ? front->threads : 0) < cores);
            std::vector<std::vector<u8>> pending(count);
            std::atomic<size_t> cursor {first};
            std::mutex errors;
            std::exception_ptr failure;
            auto stop = [&]
            {
                cursor.store(next);
                std::lock_guard lock(errors);
                if (!failure)
                    failure = std::current_exception();
            };
            auto prepare = [&]
            {
                try
                {
                    for (size_t i = cursor++; i < next; i = cursor++)
                        process(buffered[i], pending[i - first], false);
                }
                catch (...)
                {
                    stop();
                }
            };
            try
            {
                for (size_t i = front ? 0 : 1; i < workers; ++i)
                    queue.enqueue(prepare);
                if (front)
                {
                    std::vector<u8> input;
                    process(*front, input, true);
                }
                else
                    prepare();
            }
            catch (...)
            {
                stop();
            }
            queue.wait();
            if (failure)
                std::rethrow_exception(failure);
            for (size_t i = first; i < next; ++i)
                append(buffered[i], pending[i - first]);
        }
        progress.setLimited(false);
        // 7z assigns streams to nonempty files in physical order. Empty files
        // and folders consume no stream, even if offsets coincide.
        if (!zip && !serial)
            std::stable_sort(entries.begin() + tree.folders.size(), entries.end(),
                             [](const Entry& a, const Entry& b) { return a.offset < b.offset; });
        if (zip)
            zipFinish(out, entries);
        else
            sevenFinish(out, entries, codec.method, options.level);
        out.file.close();
        progress.setTimes(ready - start, Time::ms() - ready);
        progress.setBytesOut(out.position);

        SourceChanges changes;
        for (size_t i = 0; i < tree.files.size(); ++i)
        {
            check(progress);
            const auto& file = tree.files[i];
            auto source = nativePath(file.source);
            std::error_code ec;
            auto size = fs::file_size(source, ec);
            if (ec)
                changes.push_back({file.source, hbs::SourceChange::Kind::Removed, ec.message()});
            else if (size != file.size || fs::last_write_time(source, ec) != times[i] || ec)
                changes.push_back({file.source, hbs::SourceChange::Kind::Modified,
                    size != file.size ? "size changed" : ec ? ec.message() : "timestamp changed"});
        }
        if (!changes.empty() && !progress.reviewChanges(changes))
            MANGO_EXCEPTION("Cancelled.");
        if (out.verify)
            verifyOutput(temp, out, progress);
        check(progress);
        if (fs::exists(fs::symlink_status(dest)))
            MANGO_EXCEPTION("Output already exists: {}", path);
        fs::rename(temp, dest);
        progress.finish(Phase::Done, fmt::format("Compressed {} → {}", formatBytes(tree.bytes), formatBytes(out.position)));
    }
}
