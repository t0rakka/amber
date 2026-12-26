// Amber continuous archive regression tester.
// Copyright (C) 2026 Twilight Finland 3D Oy Ltd.
#define MANGO_IMPLEMENT_MAIN
#include <mango/core/system.hpp>
#include "engine/job.hpp"
#include <fmt/format.h>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <thread>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace
{
    namespace fs = std::filesystem;
    using namespace amber;
    volatile std::sig_atomic_t stopped = 0;

    bool interactive()
    {
#ifdef _WIN32
        return _isatty(_fileno(stdout));
#else
        return isatty(fileno(stdout));
#endif
    }

    std::string utf8(const fs::path& path)
    {
        auto bytes = path.generic_u8string();
        return {bytes.begin(), bytes.end()};
    }

    fs::path native(std::string_view text)
    {
        return fs::path(std::u8string(text.begin(), text.end()));
    }

    void require(bool ok, const std::string& reason)
    {
        if (!ok)
            throw std::runtime_error(reason);
    }

    struct Settings
    {
        u64 seed = std::random_device{}();
        u64 first = 1;
        u64 count = 0;
        fs::path source;
    };

    u64 number(std::string_view text)
    {
        u64 value = 0;
        auto result = std::from_chars(text.data(), text.data() + text.size(), value);
        require(result.ec == std::errc{} && result.ptr == text.data() + text.size(), "Expected an unsigned integer");
        return value;
    }

    // Generate independent cases so a late failure can be replayed directly.
    void generate(const fs::path& dir, u64 seed, u64 index)
    {
        std::mt19937_64 random(seed + index);
        fs::create_directories(dir / "nested" / "empty folder");
        auto make = [&](fs::path name, size_t size, int pattern)
        {
            std::vector<char> bytes(size);
            for (size_t i = 0; i < size; ++i)
            {
                if (pattern == 0 || (pattern == 1 && (i / 65536) % 4 == 0))
                    bytes[i] = char(random());
                else if (pattern == 1)
                    bytes[i] = bytes[i % 65536];
                else if (pattern == 2)
                    bytes[i] = char((i >> 5) ^ i);
            }
            std::ofstream out(dir / name, std::ios::binary);
            out.exceptions(std::ios::badbit | std::ios::failbit);
            if (size)
                out.write(bytes.data(), size);
            out.close();
        };
        make("empty", 0, 0);
        make("nested/single byte", 1, 0);
        make(native("nested/tähti 星.txt"), 257, 2);
        make("stored.png", 131071, 0);
        make("noise.bin", 32768 + random() % 262144, 0);
        for (int i = 0; i < 3; ++i)
            make(fmt::format("nested/edge-{}", i), 65535 + i, i);
        const size_t count = index % 4 == 0 ? 80 : 6;
        for (size_t i = 0; i < count; ++i)
            make(fmt::format("nested/{}.dat", i), random() % 65536, int(random() % 4));
        make("split.bin", (4u << 20) + index % 3 - 1, 1);
    }

    struct Tree
    {
        std::map<std::string, u64> files;
        std::vector<std::string> folders;
        u64 bytes = 0;

        explicit Tree(const fs::path& root)
        {
            for (auto& item : fs::recursive_directory_iterator(root))
            {
                if (stopped)
                    throw std::runtime_error("Interrupted");
                const auto name = utf8(item.path().lexically_relative(root));
                auto type = item.symlink_status().type();
                if (type == fs::file_type::directory)
                    folders.push_back(name);
                else
                {
                    require(type == fs::file_type::regular, "Unsupported link or special file: " + name);
                    auto size = item.file_size();
                    files.emplace(name, size);
                    bytes += size;
                }
            }
            std::sort(folders.begin(), folders.end());
        }
    };

    struct Test
    {
        const Settings& settings;
        u64 index;
        CompressOptions options;
        fs::path root, source, archive;
        std::string label, stage, member;
        double speed = 0;
        u64 inputBytes = 0, outputBytes = 0, fileCount = 0, writeMs = 0;
        bool owned = false;
        bool tty = interactive();
        int last = -1;
        Job job;

        Test(const Settings& config, u64 id, const CompressOptions& choice)
            : settings(config), index(id), options(choice)
        {
            const char* ext = options.format == OutputFormat::Hbs ? "hbs" :
                              options.format == OutputFormat::Zip ? "zip" : "7z";
            label = fmt::format("#{} {:3} {:7} L{:02}", index, ext, options.method, options.level);
            root = fs::temp_directory_path() / fmt::format("amber-{}-{}-{}", settings.seed, id, std::random_device{}());
            archive = root / ("archive." + std::string(ext));
            source = settings.source.empty() ? root / "input" : settings.source;
        }

        void show(double percent)
        {
            if (!tty)
                return;
            int value = std::clamp(int(percent * 10), last, 1000);
            if (value == last)
                return;
            last = value;
            int n = value / 50;
            std::cout << fmt::format("\r{} [{}{}] {:5.1f}% {:<10}", label, std::string(n, '='),
                                     std::string(20 - n, ' '), value / 10.0, stage) << std::flush;
        }

        void line(const char* status)
        {
            if (tty)
                std::cout << '\r';
            std::cout << fmt::format("{} {:9.1f} MiB/s  {}", label, speed, status)
                      << (tty ? "                    " : "") << std::endl;
        }

        ProgressSnapshot wait(double begin, double end)
        {
            while (job.running())
            {
                auto p = job.snapshot();
                if (stopped)
                    job.cancel();
                if (p.changes)
                {
                    job.cancel();
                    std::string reason = "Source changed during compression";
                    for (auto& change : *p.changes)
                        reason += "\n" + change.filename + "  " + change.reason;
                    throw std::runtime_error(reason);
                }
                double fraction = p.fraction;
                if (stage == "compress")
                {
                    fraction = p.readback_started ? .9 + .1 * fraction : .9 * fraction;
                    if (p.readback_started)
                        stage = "readback";
                }
                else if (stage == "readback")
                    fraction = .9 + .1 * fraction;
                show(begin + (end - begin) * fraction);
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            auto p = job.progress().takeResult();
            if (p.phase != Phase::Done)
            {
                auto msg = fmt::format("{}\nProcessed {} / {} bytes, {} / {} blocks, {} ms",
                    p.error.empty() ? p.message : p.error, p.bytes_done, p.bytes_in, p.blocks_done, p.blocks_total, p.elapsed_ms);
                for (auto block : p.verify.damaged_blocks)
                    msg += fmt::format("\nDamaged block {}", block);
                for (auto& f : p.verify.files)
                    if (f.checked && !f.ok)
                        msg += fmt::format("\n{} size {} expected {:08x} actual {:08x}", f.name, f.size, f.expected, f.actual);
                throw std::runtime_error(msg);
            }
            show(end);
            return p;
        }

        void compare(const Tree& original)
        {
            stage = "compare";
            Tree actual(root / "output");
            for (auto& dir : original.folders)
                require(std::binary_search(actual.folders.begin(), actual.folders.end(), dir), "Missing folder: " + dir);
            for (auto& dir : actual.folders)
                require(std::binary_search(original.folders.begin(), original.folders.end(), dir), "Unexpected folder: " + dir);
            for (auto& [name, size] : actual.files)
                require(original.files.contains(name), "Unexpected file: " + name);

            std::vector<unsigned char> a(1 << 20), b(a.size());
            u64 done = 0;
            for (auto& [name, size] : original.files)
            {
                member = name;
                require(actual.files.contains(name), "Missing file");
                require(size == actual.files.at(name), fmt::format("Size mismatch: expected {}, got {}", size, actual.files.at(name)));
                const auto path = source / native(name);
                require(fs::file_size(path) == size, "Source size changed");
                std::ifstream in(path, std::ios::binary), out(root / "output" / native(name), std::ios::binary);
                require(in && out, "Unable to open comparison pair");
                for (u64 pos = 0; pos < size;)
                {
                    if (stopped)
                        throw std::runtime_error("Interrupted");
                    const auto n = std::min<u64>(a.size(), size - pos);
                    if (!in.read(reinterpret_cast<char*>(a.data()), n) || !out.read(reinterpret_cast<char*>(b.data()), n))
                        throw std::runtime_error(fmt::format("Short read at offset {}", pos));
                    auto mismatch = std::mismatch(a.begin(), a.begin() + n, b.begin());
                    if (mismatch.first != a.begin() + n)
                        throw std::runtime_error(fmt::format("Byte mismatch at offset {} of {}. Expected {:02x}, got {:02x}",
                            pos + (mismatch.first - a.begin()), size, *mismatch.first, *mismatch.second));
                    pos += n;
                    done += n;
                    show(85 + 15.0 * done / original.bytes);
                }
            }
            member.clear();
        }

        void run()
        {
            stage = "prepare";
            show(0);
            if (!settings.source.empty())
            {
                // Account for filesystem aliases and case-insensitive path comparisons.
                auto parent = fs::canonical(root.parent_path());
                for (;;)
                {
                    require(!fs::equivalent(parent, source), "Temporary directory inside source tree");
                    if (parent == parent.root_path())
                        break;
                    parent = parent.parent_path();
                }
            }
            require(fs::create_directory(root), "Cannot reserve private test directory");
            owned = true;
            if (settings.source.empty())
                generate(source, settings.seed, index);
            Tree original(source);
            fileCount = original.files.size();
            inputBytes = original.bytes;
            require(!original.files.empty(), "No source files");
            stage = "compress";
            job.startCompress({utf8(source) + "/"}, utf8(archive), options);
            auto result = wait(0, 50);
            writeMs = result.compress_ms;
            outputBytes = fs::file_size(archive);
            speed = inputBytes * 1000.0 / (1048576.0 * std::max<u64>(1, writeMs));
            require(result.readback_started && result.readback_done == outputBytes, "Incomplete archive readback");
            if (options.format == OutputFormat::Hbs)
            {
                stage = "fast check";
                job.startVerify(utf8(archive), true);
                require(wait(50, 55).verify.passed, "Stored verification failed");
            }
            stage = "verify";
            job.startVerify(utf8(archive));
            require(wait(55, 70).verify.passed, "Full verification failed");
            stage = "extract";
            job.startExtract(utf8(archive), utf8(root / "output"), true);
            require(wait(70, 85).verify.passed, "Extraction verification failed");
            compare(original);
            stage = "cleanup";
            fs::remove_all(root);
            line("PASSED");
        }
    };
}

#if defined(_WIN32)
// Mango's Windows entry point is WinMain; this console tool needs main.
int main(int argc, const char** argv)
{
    return mangoMain(mango::CommandLine(argc, argv));
}
#endif

int mangoMain(const mango::CommandLine& commands)
{
    Settings config;
    try
    {
        for (size_t i = 1; i < commands.size(); ++i)
        {
            auto arg = commands[i];
            if (arg == "--help")
            {
                std::cout << "tester [--seed N] [--case N] [--count N] [folder]\n"
                             "Default: generated files, continuous until Ctrl+C. Cases start at 1.\n";
                return 0;
            }
            if (arg == "--seed" || arg == "--case" || arg == "--count")
            {
                require(++i < commands.size(), "Missing numeric argument");
                auto value = number(commands[i]);
                if (arg == "--seed")
                    config.seed = value;
                else if (arg == "--case")
                    config.first = value;
                else
                    config.count = value;
            }
            else
            {
                require(!arg.starts_with('-') && config.source.empty(), "Usage: tester [--seed N] [--case N] [--count N] [folder]");
                config.source = fs::canonical(native(arg));
                require(fs::is_directory(config.source), "Expected a source folder");
            }
        }
        require(config.first != 0, "Cases start at 1");
        std::signal(SIGINT, [](int) { stopped = 1; });

        std::vector<CompressOptions> cases;
        for (auto format : {OutputFormat::Hbs, OutputFormat::Zip, OutputFormat::SevenZip})
        {
            for (const auto& codec : mango::getCompressors())
            {
                if (!supportsCodec(format, codec.name))
                    continue;
                CompressOptions options;
                options.format = format;
                options.method = codec.name;
                options.verify_write = true;
                cases.push_back(options);
            }
        }
        require(!cases.empty(), "No codecs registered");
        std::cout << "Amber tester   seed " << config.seed << "   " << cases.size()
                  << " combinations   " << (config.source.empty() ? "generated files" : utf8(config.source)) << std::endl;
        for (u64 id = config.first; !stopped && (!config.count || id - config.first < config.count); ++id)
        {
            auto options = cases[(id - 1) % cases.size()];
            const u64 pass = (id - 1) / cases.size();
            options.keep_raw = pass % 2 == 0;
            options.store_threshold = pass % 4 == 2 ? 98 : 95;
            const auto levels = options.levels();
            const int range = levels.maximum - levels.minimum + 1;
            options.level = levels.minimum + int((pass + levels.balanced - levels.minimum) % range);
            Test test(config, id, options);
            try
            {
                test.run();
            }
            catch (const std::exception& e)
            {
                test.job.cancel();
                while (test.job.running())
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                if (stopped)
                {
                    test.line("STOPPED");
                    if (test.owned)
                        fs::remove_all(test.root);
                    return 130;
                }
                test.line("FAILED");
                const auto report = fmt::format(
                    "Amber tester failure\nCase: {}   seed {}\nPhase: {}\nError: {}\n"
                    "Method: {} level {}   raw {} threshold {}%   readback on\n"
                    "Files: {}   input {} bytes   archive {} bytes   write {} ms\n"
                    "Workspace: {}\nSource: {}\nArchive: {}\nMember: {}\n"
                    "Replay: tester --seed {} --case {} --count 1{}\n{}\n",
                    test.label, config.seed, test.stage, e.what(), options.method, options.level,
                    options.keep_raw, options.store_threshold, test.fileCount, test.inputBytes, test.outputBytes, test.writeMs,
                    utf8(test.root), utf8(test.source),
                    utf8(test.archive), test.member, config.seed, id,
                    config.source.empty() ? "" : " \"" + utf8(config.source) + "\"", mango::getSystemInfo());
                std::cerr << report;
                if (test.owned)
                    std::ofstream(test.root / "failure.txt") << report;
                return 1;
            }
        }
        return stopped ? 130 : 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << "Tester: " << e.what() << '\n';
        return 2;
    }
}
