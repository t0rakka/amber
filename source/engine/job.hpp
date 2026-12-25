/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#pragma once

#include "compress.hpp"
#include "extract.hpp"
#include "inspect.hpp"
#include "progress.hpp"

#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace amber
{
    class Job
    {
    public:
        Job();
        ~Job();

        Job(const Job&) = delete;
        Job& operator=(const Job&) = delete;

        void startCompress(std::vector<std::string> inputs, std::string archive, CompressOptions options);
        void startExtract(std::string archive, std::string destination, bool verify);
        void startVerify(std::string archive, bool fast = false);
        void cancel();
        bool running() const;
        ProgressSnapshot snapshot() const;
        Progress& progress() { return m_progress; }

    private:
        void join();

        Progress m_progress;
        std::thread m_thread;
        std::atomic<bool> m_running { false };
    };
}
