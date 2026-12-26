// Amber archive tests. Copyright (C) 2026 Twilight Finland 3D Oy Ltd.
#define MANGO_IMPLEMENT_MAIN
#include <mango/core/system.hpp>
#include "engine/archive.hpp"
#include "engine/extract.hpp"
#include "engine/formats.hpp"
#include <filesystem>
#include <iostream>
#include <random>

namespace fs = std::filesystem;
using namespace amber;

static void require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

static std::string read(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    require(input.good(), "Cannot open test output");
    return {std::istreambuf_iterator<char>(input), {}};
}

static void hbsRatios(const std::string& root)
{
    const auto dir = root + "ratios/";
    fs::create_directory(dir);
    std::ofstream(dir + "first.txt") << std::string(4096, 'a');
    std::ofstream(dir + "second.txt") << std::string(8192, 'b');
    std::ofstream(dir + "large.bin") << std::string(9 << 20, 'c');
    const auto path = root + "ratios.hbs";
    Progress progress;
    progress.reset();
    compressArchive({dir}, path, {}, progress);
    const auto info = inspectArchive(path);
    size_t shared = 0, split = 0;
    for (const auto& entry : info.entries)
    {
        if (entry.folder)
            continue;
        require(entry.packedPercent > 0 && entry.packedPercent < 100, "Invalid HBS ratio");
        if (entry.segments > 1)
        {
            require(!entry.estimated, "Split file should have an exact ratio");
            ++split;
        }
        else if (entry.estimated)
            ++shared;
    }
    require(split == 1 && shared == 2, "Incorrect split or shared ratios");

    CompressOptions options;
    options.level = 0;
    progress.reset();
    compressArchive({dir}, path, options, progress);
    for (const auto& entry : inspectArchive(path).entries)
        if (!entry.folder)
            require(entry.stored && entry.packedPercent == 100 && !entry.estimated, "Zstd 0 must store");
}

static void roundTrip(OutputFormat format, const std::string& method, const std::string& root)
{
    CompressOptions options;
    options.format = format;
    options.method = method;
    options.verify_write = true;
    const bool zip = format == OutputFormat::Zip;
    const auto path = root + method + (zip ? ".zip" : format == OutputFormat::Hbs ? ".hbs" : ".7z");
    Progress progress;
    progress.reset();
    compressArchive({root + "input/"}, path, options, progress);
    auto result = progress.takeResult();
    require(result.phase == Phase::Done && result.readback_done == fs::file_size(path), "Write/readback failed");
    if (format == OutputFormat::Hbs)
        require(result.input_consumed == result.bytes_in, "Incorrect HBS meter total");
    const auto info = inspectArchive(path);
    require(info.files == 3, "Missing file");
    for (const auto& entry : info.entries)
    {
        if (!entry.folder && entry.size)
        {
            require(entry.packedPercent > 0, "Missing packed ratio");
            if (entry.stored)
                require(entry.packedPercent == 100, "Incorrect stored ratio");
        }
    }
    progress.reset();
    verifyArchive(path, progress);
    auto report = progress.takeResult().verify;
    require(report.passed && report.checked >= (zip ? 3u : 2u), "Verification failed");

    progress.reset();
    extractArchive(path, path + ".out", true, progress);
    require(progress.takeResult().phase == Phase::Done, "Extraction failed");
    for (auto file : {"nested/message.txt", "empty", "image.png"})
        require(read(root + "input/" + file) == read(path + ".out/" + file), "File content changed");
    require(fs::is_directory(path + ".out/nested/blank"), "Missing empty directory");

    if (zip && method == "none")
    {
        auto offset = read(path).find("test payload");
        require(offset != std::string::npos, "Expected stored payload");
        std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary);
        file.seekp(offset);
        file.put('X');
        file.close();
        progress.reset();
        verifyArchive(path, progress);
        require(progress.takeResult().verify.errors == 1, "ZIP damage went unnoticed");
    }
    std::cout << path << " passed\n";
}

// A single large file has exclusive use of the 7z writer. Force a late
// switch to Copy and check both the restored archive CRC and the file CRC.
static void directCommit(const std::string& root)
{
    const auto source = root + "direct.bin";
    std::string data(10 << 20, 'a');
    std::mt19937 rng(37);
    for (size_t i = 0; i < data.size() / 2; ++i)
        data[i] = char(rng());
    std::ofstream(source, std::ios::binary).write(data.data(), data.size());

    CompressOptions options;
    options.format = OutputFormat::SevenZip;
    options.method = "lzma2";
    options.verify_write = true;
    for (int threshold : { 40, 95 })
    {
        const auto path = root + "direct-" + std::to_string(threshold) + ".7z";
        options.store_threshold = threshold;
        Progress progress;
        progress.reset();
        compressArchive({source}, path, options, progress);
        auto result = progress.takeResult();
        require(result.phase == Phase::Done && result.bytes_done == data.size(), "Direct commit progress");
        require(result.readback_done == fs::file_size(path), "Direct commit readback");
        require((fs::file_size(path) < data.size()) == (threshold == 95), "Unexpected raw fallback");
        progress.reset();
        extractArchive(path, path + ".out", true, progress);
        require(progress.takeResult().phase == Phase::Done, "Direct commit extraction");
        require(read(path + ".out/direct.bin") == data, "Direct commit bytes");
    }
}

static void multiFileProgress(const std::string& root, bool serial, const std::string& method)
{
    const auto input = root + "parallel/";
    fs::create_directory(input);
    std::mt19937 rng(71);
    std::string noise(256 * 1024, ' ');
    for (char& byte : noise)
        byte = char(rng());

    // Mix compressed streams, late fallback and an explicitly stored file.
    // The total must include each input byte once, regardless of commit order.
    size_t total = 0;
    for (int i = 0; i < 12; ++i)
    {
        std::string data = noise + std::string(4096 + i, 'x');
        if (i % 2)
            data += noise;
        const auto name = std::to_string(i) + (i == 0 ? ".png" : ".bin");
        std::ofstream(input + name, std::ios::binary).write(data.data(), data.size());
        total += data.size();
    }
    CompressOptions options;
    options.format = OutputFormat::SevenZip;
    options.method = method;
    options.one_file = serial;
    options.verify_write = true;
    const auto path = root + method + (serial ? "-serial.7z" : "-parallel.7z");
    Progress progress;
    progress.reset();
    compressArchive({input}, path, options, progress);
    auto result = progress.takeResult();
    require(result.phase == Phase::Done && result.bytes_done == total &&
            result.bytes_in == total, "Multi-file input accounting");
    progress.reset();
    verifyArchive(path, progress);
    auto report = progress.takeResult().verify;
    require(report.passed && report.checked == 12, "Multi-file checksums");
    if (serial)
    {
        progress.reset();
        extractArchive(path, path + ".out", true, progress);
        require(progress.takeResult().phase == Phase::Done, "Serial extraction");
        for (const auto& file : fs::directory_iterator(input))
            require(read(file.path()) == read(fs::path(path + ".out") / file.path().filename()),
                    "Serial stream ordering or raw fallback");
    }
}

static void deferredWrites(const std::string& root)
{
    const auto input = root + "deferred/";
    fs::create_directory(input);
    std::mt19937 rng(71);
    std::string data(16 << 20, 'a');
    for (size_t i = 0; i < (2 << 20); ++i)
        data[i] = char(rng());
    std::ofstream(input + "main.bin", std::ios::binary).write(data.data(), data.size());
    std::ofstream(input + "copy.png", std::ios::binary).write(data.data(), 32000);
    std::ofstream(input + "empty");
    for (int i = 0; i < 10; ++i)
        std::ofstream(input + std::to_string(i) + ".txt") << std::string(200000, char('a' + i));

    // At 6% the direct stream must rewind and replace its partial payload.
    // The small text streams should remain compressed in either case.
    for (int threshold : {6, 95})
    {
        CompressOptions options;
        options.format = OutputFormat::SevenZip;
        options.method = "lzma2";
        options.verify_write = true;
        options.store_threshold = threshold;
        const auto path = root + "deferred-" + std::to_string(threshold) + ".7z";
        Progress progress;
        progress.reset();
        compressArchive({input}, path, options, progress);
        auto result = progress.takeResult();
        require(result.phase == Phase::Done && result.bytes_done == data.size() + 2032000,
                "Deferred input accounting");
        require((fs::file_size(path) > data.size()) == (threshold == 6), "Deferred fallback");
        require(result.readback_done == fs::file_size(path), "Deferred readback");
        progress.reset();
        extractArchive(path, path + ".out", true, progress);
        require(progress.takeResult().phase == Phase::Done, "Deferred extraction");
        for (const auto& file : fs::directory_iterator(input))
            require(read(file.path()) == read(fs::path(path + ".out") / file.path().filename()),
                    "Deferred member content");
    }
}

static void storeFormats(const std::string& root)
{
    for (auto name : {"icon.APNG", "image.SvGz", "movie.hevc", "book.m4b", "lib.whl",
                      "app.jar", "data.tzst", "doc.xlsm", "asset.3mf", "font.woff2"})
        require(isStoreFormat(name), "Missed a compressed format");
    for (auto name : {"game.pack", "image.bmp", "data.tar", "sound.wav", "icon.svg",
                      "bundle.jar.txt", "folder.zip/file", "file"})
        require(!isStoreFormat(name), "Incorrectly skipped a compressible input");
    require(isStoreFormat("repo/.git/objects/pack/pack-" + std::string(64, 'b') + ".pack"),
            "Missed Git pack");

    const auto input = root + "formats/";
    fs::create_directory(input);
    // Repetitive bytes make it obvious if the encoder was actually run.
    for (auto name : {"first.WOFF2", "second.kra"})
        std::ofstream(input + name) << std::string(4096, 'a');
    for (auto format : {OutputFormat::Hbs, OutputFormat::Zip, OutputFormat::SevenZip})
    {
        for (bool raw : {true, false})
        {
            CompressOptions options;
            options.format = format;
            options.method = "deflate";
            options.keep_raw = raw;
            const auto path = root + (raw ? "formats-skip" : "formats-force") +
                (format == OutputFormat::Hbs ? ".hbs" : format == OutputFormat::Zip ? ".zip" : ".7z");
            Progress progress;
            progress.reset();
            compressArchive({input}, path, options, progress);
            const auto info = inspectArchive(path);
            require(info.files == 2, "Missing stored format input");
            for (const auto& entry : info.entries)
                if (!entry.folder)
                    require(entry.stored == raw, "Store incompressible raw override");
            if (format == OutputFormat::Hbs && raw)
                require(info.summary.fused_blocks == 1 && info.summary.stored_blocks == 1,
                        "Small stored files should share one HBS block");
        }
    }
}

static void rawScreening(const std::string& root)
{
    const auto input = root + "screen/";
    fs::create_directories(input + "objects/pack/");
    const auto pack = "objects/pack/pack-" + std::string(40, 'a') + ".pack";
    const std::string plain(256 << 10, 'x');
    std::ofstream(input + pack, std::ios::binary) << plain;
    std::ofstream(input + "game.pack", std::ios::binary) << plain;
    std::mt19937 random(17);
    std::string tile(128 << 10, ' ');
    for (char& c : tile)
        c = char(random());
    std::ofstream(input + "tiles.bin", std::ios::binary) << tile << tile;

    for (bool raw : {true, false})
    {
        CompressOptions options;
        options.format = OutputFormat::SevenZip;
        options.method = "lzma2";
        options.keep_raw = raw;
        options.verify_write = true;
        const auto path = root + (raw ? "screen.7z" : "force.7z");
        Progress progress;
        progress.reset();
        compressArchive({input}, path, options, progress);
        require(progress.takeResult().phase == Phase::Done, "Raw screening write");
        // Only the Git pack should bypass compression. The second copy
        // of the random tile should cost almost nothing in either mode.
        const auto expected = tile.size() + (raw ? plain.size() : 0);
        require(fs::file_size(path) >= expected && fs::file_size(path) < expected + 16384,
                "Unexpected raw storage decision");
        progress.reset();
        extractArchive(path, path + ".out", true, progress);
        require(progress.takeResult().phase == Phase::Done, "Raw screening extraction");
        for (auto name : {pack, std::string("game.pack"), std::string("tiles.bin")})
            require(read(input + name) == read(fs::path(path + ".out") / name), "Raw screening data");
    }
}

// A large stored transfer triggers parallel CRC. If the waiting thread
// steals a worker needing the writer lock, the old scheduler deadlocks.
static void mixedSchedule(const std::string& root)
{
    const auto input = root + "schedule/";
    fs::create_directory(input);
    std::string data(8 << 20, 'x');
    std::ofstream(input + "raw.jpg", std::ios::binary).write(data.data(), data.size());
    for (int i = 0; i < 40; ++i)
    {
        data[0] = char(i);
        std::ofstream(input + std::to_string(i) + ".dat", std::ios::binary)
            .write(data.data(), i < 8 ? 4 << 20 : 4096);
    }
    const auto path = root + "scheduled.7z";
    CompressOptions options;
    options.format = OutputFormat::SevenZip;
    options.method = "lzma2";
    options.verify_write = true;
    Progress progress;
    progress.reset();
    compressArchive({input}, path, options, progress);
    auto result = progress.takeResult();
    require(result.phase == Phase::Done && result.bytes_done == (40 << 20) + 32 * 4096,
            "Mixed schedule input accounting");
    progress.reset();
    extractArchive(path, path + ".out", true, progress);
    require(progress.takeResult().phase == Phase::Done, "Mixed schedule extraction");
    for (const auto& file : fs::directory_iterator(input))
        require(read(file.path()) == read(fs::path(path + ".out") / file.path().filename()),
                "Scheduled output order");
}

// The large member must follow the buffered batch even if discovered first.
static void sizeHandoff(const std::string& root)
{
    const auto large = root + "large.dat";
    const auto small = root + "small.dat";
    const auto medium = root + "medium.dat";
    {
        std::ofstream out(large, std::ios::binary);
        const std::string block(1 << 20, 'a');
        for (int i = 0; i < 64; ++i)
            out << block;
    }
    std::ofstream(small) << std::string(4096, 's');
    std::ofstream(medium) << std::string(2 << 20, 'm');

    for (auto format : {OutputFormat::Zip, OutputFormat::SevenZip})
    {
        const bool zip = format == OutputFormat::Zip;
        CompressOptions options;
        options.format = format;
        options.method = zip ? "deflate" : "lzma2";
        options.verify_write = true;
        options.keep_raw = false;
        const auto path = root + (zip ? "ordered.zip" : "ordered.7z");
        Progress progress;
        progress.reset();
        compressArchive({large, medium, small}, path, options, progress);
        const auto result = progress.takeResult();
        require(result.phase == Phase::Done && result.bytes_done == (66 << 20) + 4096,
                "Size handoff input accounting");
        // ZIP local headers contain UTF-8 names. The 7z index lists names
        // in physical stream order using UTF-16LE.
        const auto bytes = read(path);
        auto position = [&](const char* name)
        {
            std::string encoded;
            while (*name)
            {
                encoded += *name++;
                if (!zip)
                    encoded += char(0);
            }
            return bytes.find(encoded);
        };
        const auto last = position("large.dat");
        require(position("small.dat") < position("medium.dat") &&
                position("medium.dat") < last && last != std::string::npos, "Size handoff order");
        progress.reset();
        verifyArchive(path, progress);
        const auto report = progress.takeResult().verify;
        require(report.passed && report.checked == 3, "Size handoff verification");
    }
}

static void countOverflow(const std::string& path)
{
    archive::Output out;
    out.file.open(path, std::ios::binary);
    std::vector<archive::Entry> entries(65537);
    for (size_t i = 0; i < entries.size(); ++i)
    {
        auto& e = entries[i];
        e.name = std::to_string(i);
        e.offset = out.position;
        archive::zipLocal(out, e);
    }
    archive::zipFinish(out, entries);
    out.file.close();
    require(archive::zipChecksums(path).size() == entries.size(), "ZIP64 CRC count");
    require(inspectArchive(path).files == entries.size(), "ZIP64 file count");
}

#if defined(_WIN32)
// Mango's Windows entry point is WinMain; this console tool needs main.
int main(int argc, const char** argv)
{
    return mangoMain(mango::CommandLine(argc, argv));
}
#endif

int mangoMain(const mango::CommandLine&)
{
    auto root = "amber-test-" + std::to_string(mango::Time::ms()) + "/";
    try
    {
        require(fs::create_directory(root), "Test directory exists");
        fs::create_directories(root + "input/nested/blank");
        std::ofstream(root + "input/nested/message.txt") << "test payload" << std::string(200000, 'a');
        std::ofstream(root + "input/empty");
        std::ofstream(root + "input/image.png") << "stored";
        for (auto format : {OutputFormat::Hbs, OutputFormat::Zip, OutputFormat::SevenZip})
        {
            CompressOptions options;
            options.format = format;
            for (auto intent : {Intent::Fast, Intent::Balanced, Intent::Maximum, Intent::FastDecompress, Intent::StoreOnly})
            {
                auto preset = applyIntent(intent, options);
                require(supportsCodec(format, preset.method), "Invalid preset codec");
                require(preset.level == preset.levels().clamp(preset.level), "Invalid preset level");
            }
        }
        hbsRatios(root);
        roundTrip(OutputFormat::Hbs, "zstd", root);
        roundTrip(OutputFormat::Hbs, "none", root);
        for (auto method : {"none", "deflate", "zlib"})
            roundTrip(OutputFormat::Zip, method, root);
        for (auto method : {"none", "lzma", "lzma2", "deflate", "bzip2", "zstd"})
            roundTrip(OutputFormat::SevenZip, method, root);
        directCommit(root);
        deferredWrites(root);
        storeFormats(root);
        rawScreening(root);
        mixedSchedule(root);
        sizeHandoff(root);
        multiFileProgress(root, false, "lzma2");
        multiFileProgress(root, true, "lzma2");
        multiFileProgress(root, true, "lzma");
        countOverflow(root + "many.zip");
        fs::remove_all(root);
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << root << ": " << e.what() << '\n';
        return 1;
    }
}
