// Amber archive tests. Copyright (C) 2026 Twilight Finland 3D Oy Ltd.
#define MANGO_IMPLEMENT_MAIN
#include <mango/core/system.hpp>
#include "engine/archive.hpp"
#include "engine/extract.hpp"
#include <filesystem>
#include <iostream>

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
    require(inspectArchive(path).files == 3, "Missing file");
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
        roundTrip(OutputFormat::Hbs, "zstd", root);
        for (auto method : {"none", "deflate", "zlib"})
            roundTrip(OutputFormat::Zip, method, root);
        for (auto method : {"none", "lzma", "lzma2", "deflate", "bzip2", "zstd"})
            roundTrip(OutputFormat::SevenZip, method, root);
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
