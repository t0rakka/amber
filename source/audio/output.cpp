#include "output.hpp"
#include <array>
#include <atomic>
#include <thread>
#include <chrono>

#if defined(__APPLE__)
#include <AudioToolbox/AudioToolbox.h>
#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#elif defined(AMBER_ALSA)
#include <alsa/asoundlib.h>
#endif

namespace amber::audio
{
    struct Output::Device
    {
        static constexpr size_t frames = 480;
        using Buffer = std::array<int16_t, frames>;
        Render render;
        void* context;

        Device(Render callback, void* user) : render(callback), context(user) {}

#if defined(__APPLE__)
        AudioQueueRef queue = nullptr;
        std::atomic<bool> closing {false};

        bool enqueue(AudioQueueBufferRef buffer)
        {
            render(context, {static_cast<int16_t*>(buffer->mAudioData), frames});
            buffer->mAudioDataByteSize = sizeof(Buffer);
            return AudioQueueEnqueueBuffer(queue, buffer, 0, nullptr) == noErr;
        }

        static void fill(void* user, AudioQueueRef, AudioQueueBufferRef buffer)
        {
            auto& self = *static_cast<Device*>(user);
            if (!self.closing.load())
                self.enqueue(buffer);
        }

        bool start(int rate)
        {
            AudioStreamBasicDescription fmt {};
            fmt.mSampleRate = rate;
            fmt.mFormatID = kAudioFormatLinearPCM;
            fmt.mFormatFlags = kLinearPCMFormatFlagIsSignedInteger | kLinearPCMFormatFlagIsPacked;
            fmt.mBytesPerPacket = fmt.mBytesPerFrame = 2;
            fmt.mFramesPerPacket = fmt.mChannelsPerFrame = 1;
            fmt.mBitsPerChannel = 16;
            if (AudioQueueNewOutput(&fmt, fill, this, nullptr, nullptr, 0, &queue) != noErr)
                return false;
            for (int i = 0; i < 3; ++i)
            {
                AudioQueueBufferRef buffer = nullptr;
                if (AudioQueueAllocateBuffer(queue, sizeof(Buffer), &buffer) != noErr)
                    return false;
                if (!enqueue(buffer))
                    return false;
            }
            return AudioQueueStart(queue, nullptr) == noErr;
        }

        ~Device()
        {
            closing = true;
            if (queue)
                AudioQueueDispose(queue, true);
        }
#elif defined(_WIN32)
        HWAVEOUT wave = nullptr;
        HANDLE ready = nullptr;
        // 20 ms slices keep WinMM ahead of the WASAPI engine period.
        static constexpr size_t block = 960;
        static constexpr int queued = 4;
        std::array<int16_t, block> buffers[queued] {};
        WAVEHDR headers[queued] {};
        std::jthread worker;

        bool start(int rate)
        {
            WAVEFORMATEX fmt {WAVE_FORMAT_PCM, 1, DWORD(rate), DWORD(rate*2), 2, 16, 0};
            // CALLBACK_EVENT requires a manual-reset event.
            ready = CreateEvent(nullptr, TRUE, FALSE, nullptr);
            if (!ready || waveOutOpen(&wave, WAVE_MAPPER, &fmt, DWORD_PTR(ready), 0, CALLBACK_EVENT) != MMSYSERR_NOERROR)
                return false;
            for (int i = 0; i < queued; ++i)
            {
                auto& h = headers[i];
                h.lpData = reinterpret_cast<char*>(buffers[i].data());
                h.dwBufferLength = DWORD(sizeof(buffers[i]));
                if (waveOutPrepareHeader(wave, &h, sizeof(h)) != MMSYSERR_NOERROR)
                    return false;
            }
            ResetEvent(ready);
            worker = std::jthread([this](std::stop_token stop)
            {
                SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
                auto submit = [this](int i)
                {
                    render(context, buffers[i]);
                    return waveOutWrite(wave, &headers[i], sizeof(WAVEHDR)) == MMSYSERR_NOERROR;
                };
                for (int i = 0; i < queued; ++i)
                    if (!submit(i))
                        return;
                while (!stop.stop_requested())
                {
                    WaitForSingleObject(ready, 50);
                    ResetEvent(ready);
                    if (stop.stop_requested())
                        break;
                    // Event callbacks are not queued; refill every completed buffer.
                    for (int i = 0; i < queued; ++i)
                        if ((headers[i].dwFlags & WHDR_DONE) && !submit(i))
                            return;
                }
            });
            return true;
        }

        ~Device()
        {
            if (worker.joinable())
            {
                worker.request_stop();
                SetEvent(ready);
                worker.join();
            }
            if (wave)
            {
                waveOutReset(wave);
                for (auto& h : headers)
                    if (h.dwFlags & WHDR_PREPARED)
                        waveOutUnprepareHeader(wave, &h, sizeof(h));
                waveOutClose(wave);
            }
            if (ready)
                CloseHandle(ready);
        }
#elif defined(AMBER_ALSA)
        snd_pcm_t* pcm = nullptr;
        std::jthread worker;

        bool start(int rate)
        {
            if (snd_pcm_open(&pcm, "default", SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK) < 0 ||
                snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16, SND_PCM_ACCESS_RW_INTERLEAVED, 1, rate, 1, 40000) < 0)
                return false;
            worker = std::jthread([this](std::stop_token stop)
            {
                Buffer buffer;
                size_t offset = frames;
                while (!stop.stop_requested())
                {
                    if (offset == frames)
                    {
                        render(context, buffer);
                        offset = 0;
                    }
                    auto n = snd_pcm_writei(pcm, buffer.data()+offset, frames-offset);
                    if (n > 0)
                        offset += size_t(n);
                    else if (n == -EAGAIN || n == 0)
                        snd_pcm_wait(pcm, 20);
                    else if (snd_pcm_recover(pcm, int(n), 1) < 0)
                        break;
                }
            });
            return true;
        }

        ~Device()
        {
            if (worker.joinable())
            {
                worker.request_stop();
                worker.join();
            }
            if (pcm)
            {
                snd_pcm_drop(pcm);
                snd_pcm_close(pcm);
            }
        }
#else
        bool start(int) { return false; }
#endif
    };

    Output::Output() = default;
    Output::~Output() = default;

    bool Output::open(int sampleRate, Render render, void* context)
    {
        close();
        auto next = std::make_unique<Device>(render, context);
        if (!next->start(sampleRate))
            return false;
        device = std::move(next);
        return true;
    }

    void Output::close()
    {
        device.reset();
    }
}
