/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#include "job.hpp"

namespace amber
{
    Job::Job() = default;

    Job::~Job()
    {
        cancel();
        join();
    }

    void Job::join()
    {
        if (m_thread.joinable())
            m_thread.join();
        m_running.store(false, std::memory_order_relaxed);
    }

    bool Job::running() const
    {
        return m_running.load(std::memory_order_relaxed);
    }

    ProgressSnapshot Job::snapshot() const
    {
        return m_progress.snapshot();
    }

    void Job::cancel()
    {
        m_progress.cancel();
    }

    void Job::startCompress(std::vector<std::string> inputs, std::string archive, CompressOptions options)
    {
        join();
        m_progress.reset();
        m_running.store(true, std::memory_order_relaxed);
        m_thread = std::thread([this, inputs = std::move(inputs), archive = std::move(archive), options] ()
        {
            try
            {
                compressArchive(inputs, archive, options, m_progress);
            }
            catch (mango::Exception& e)
            {
                if (m_progress.cancelled())
                    m_progress.finish(Phase::Cancelled, "Cancelled");
                else
                    m_progress.setError(e.what());
            }
            catch (std::exception& e)
            {
                m_progress.setError(e.what());
            }
            m_running.store(false, std::memory_order_relaxed);
        });
    }

    void Job::startExtract(std::string archive, std::string destination, bool verify)
    {
        join();
        m_progress.reset();
        m_running.store(true, std::memory_order_relaxed);
        m_thread = std::thread([this, archive = std::move(archive), destination = std::move(destination), verify] ()
        {
            try
            {
                extractArchive(archive, destination, verify, m_progress);
            }
            catch (mango::Exception& e)
            {
                if (m_progress.cancelled())
                    m_progress.finish(Phase::Cancelled, "Cancelled");
                else
                    m_progress.setError(e.what());
            }
            catch (std::exception& e)
            {
                m_progress.setError(e.what());
            }
            m_running.store(false, std::memory_order_relaxed);
        });
    }

    void Job::startVerify(std::string archive, bool fast)
    {
        join();
        m_progress.reset();
        m_running.store(true, std::memory_order_relaxed);
        m_thread = std::thread([this, archive = std::move(archive), fast] ()
        {
            try
            {
                verifyArchive(archive, m_progress, fast);
            }
            catch (mango::Exception& e)
            {
                if (m_progress.cancelled())
                    m_progress.finish(Phase::Cancelled, "Cancelled");
                else
                    m_progress.setError(e.what());
            }
            catch (std::exception& e)
            {
                m_progress.setError(e.what());
            }
            m_running.store(false, std::memory_order_relaxed);
        });
    }
}
