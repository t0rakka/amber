// Amber archive writers. Copyright (C) 2026 Twilight Finland 3D Oy Ltd.
#include "archive.hpp"
#include "formats.hpp"
#include <mango/core/compress.hpp>
#include <mango/core/string.hpp>
#include <mango/core/thread.hpp>
#include <mango/filesystem/hbs.hpp>
#include <fmt/format.h>
#include <filesystem>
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

    static constexpr size_t chunk = 4 << 20;
    static constexpr u64 batchLimit = 128ull << 20;
    static constexpr u64 fileLimit = 1ull << 30;

    static void verifyOutput(const fs::path& path, const Output& out, Progress& progress)
    {
        progress.readback(0, out.position);
        if (fs::file_size(path) != out.position)
            MANGO_EXCEPTION("Archive size changed during readback.");
        std::ifstream input(path, std::ios::binary);
        input.exceptions(std::ios::badbit | std::ios::failbit);
        std::vector<u8> buffer(chunk);
        u32 sum = 0;
        for (u64 pos = 0; pos < out.position;)
        {
            check(progress);
            size_t n = std::min<u64>(chunk, out.position - pos);
            input.read(reinterpret_cast<char*>(buffer.data()), n);
            sum = crc32c(sum, {buffer.data(), n});
            pos += n;
            progress.readback(pos, out.position);
        }
        if (sum != out.checksum)
            MANGO_EXCEPTION("Written archive CRC mismatch.");
    }

    struct Payload
    {
        std::vector<u8> data;
        size_t offset = 0;
        std::exception_ptr error;
    };

    static void encode(Entry& e, Payload& payload, const std::string& path,
                       const Compressor& codec, const CompressOptions& options)
    {
        if (!e.size || e.size > fileLimit)
            return;
        auto& data = payload.data;
        data.resize(e.size);
        std::ifstream input(nativePath(path), std::ios::binary);
        if (!input.read(reinterpret_cast<char*>(data.data()), data.size()))
            MANGO_EXCEPTION("Cannot read {}", path);
        ConstMemory source(data.data(), data.size());
        e.crc = crc32(0, source);
        if (options.method == "none" || (options.keep_raw && isStoreFormat(e.name)))
            return;

        std::vector<u8> compressed(codec.bound(e.size));
        auto status = codec.compress({compressed.data(), compressed.size()}, source, options.level);
        if (!status.success)
            MANGO_EXCEPTION("{}: {}", path, status.info);
        // ZIP method 8 contains raw Deflate. Mango's zlib encoder emits
        // RFC 1950 framing (CMF/FLG and Adler-32) around the same bitstream.
        const bool wrapped = codec.method == Compressor::ZLIB;
        const size_t prefix = wrapped ? 2 : codec.method == Compressor::LZMA ? 5 :
                              codec.method == Compressor::LZMA2 ? 1 : 0;
        const size_t suffix = wrapped ? 4 : 0;
        if (status.size <= prefix + suffix || status.size > compressed.size())
            MANGO_EXCEPTION("Invalid compressed size for {}", path);
        if (wrapped && ((compressed[0] & 15) != 8 || (compressed[1] & 32) ||
                        (compressed[0] * 256 + compressed[1]) % 31))
            MANGO_EXCEPTION("Invalid zlib header for {}", path);
        u64 size = status.size - prefix - suffix;
        if (options.keep_raw && size * 100 > e.size * options.store_threshold)
            return;
        e.compressed = true;
        e.packed = size;
        if (!wrapped)
            e.properties.assign(compressed.begin(), compressed.begin() + prefix);
        payload.offset = prefix;
        compressed.resize(status.size - suffix);
        data.swap(compressed);
    }

    // Large files bypass whole-file codecs. ZIP needs the CRC before the
    // payload, so compare both passes before allowing a source-change pardon.
    static void storeLarge(Output& out, Entry& e, const std::string& path,
                           bool zip, Progress& progress, u64 done)
    {
        std::ifstream input(nativePath(path), std::ios::binary);
        std::vector<u8> buffer(chunk);
        auto stream = [&](bool write)
        {
            u32 crc = 0;
            for (u64 pos = 0; pos < e.size;)
            {
                check(progress);
                size_t n = std::min<u64>(chunk, e.size - pos);
                if (!input.read(reinterpret_cast<char*>(buffer.data()), n))
                    MANGO_EXCEPTION("Cannot read {}", path);
                crc = crc32(crc, {buffer.data(), n});
                pos += n;
                if (write)
                {
                    out.put({buffer.data(), n});
                    progress.setWritten(done + pos, out.position);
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

        // Bound both pending payloads and simultaneous codec workspaces.
        u64 done = 0;
        const size_t lanes = method == "lzma2" ? 2 : 8;
        for (size_t i = 0; i < tree.files.size();)
        {
            check(progress);
            const size_t first = i;
            u64 budget = 0;
            do
            {
                budget += tree.files[i++].size;
            } while (i < tree.files.size() && i - first < lanes && budget + tree.files[i].size <= batchLimit);
            std::vector<Payload> batch(i - first);
            ConcurrentQueue queue;
            for (size_t j = first; j < i; ++j)
            {
                queue.enqueue([&, j]
                {
                    auto& payload = batch[j - first];
                    try
                    {
                        check(progress);
                        encode(entries[tree.folders.size() + j], payload, tree.files[j].source, codec, options);
                    }
                    catch (...)
                    {
                        payload.error = std::current_exception();
                    }
                });
            }
            queue.wait();
            for (size_t j = first; j < i; ++j)
            {
                check(progress);
                auto& payload = batch[j - first];
                if (payload.error)
                    std::rethrow_exception(payload.error);
                auto& e = entries[tree.folders.size() + j];
                e.offset = out.position;
                if (e.size > fileLimit)
                    storeLarge(out, e, tree.files[j].source, zip, progress, done);
                else
                {
                    if (zip)
                        zipLocal(out, e);
                    out.put(Bytes(payload.data).subspan(payload.offset));
                }
                done += e.size;
                progress.setWritten(done, out.position);
            }
        }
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
        progress.finish(Phase::Done, fmt::format("Compressed {} → {}", formatBytes(done), formatBytes(out.position)));
    }
}
