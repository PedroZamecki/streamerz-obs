// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "tracking.h"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/resource.h>
#endif

namespace face
{
struct Result {
    std::array<Motion, limit> tracks{};
    uint64_t time = 0;
    unsigned hz = 15, costUs = 0;
    bool failed = false;
};

// Single input slot. Never queue a picture behind a slow inference. The graphics
// thread only tries a lock, and never holds one while the tracker runs.
class Worker
{
    Frame frame{};
    Result latest;
    std::mutex lock;
    std::condition_variable wake;
    bool pending = false;
    std::atomic<bool> closing{false};
    std::thread thread;

    void run(Factory make)
    {
#ifdef _WIN32
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#else
        setpriority(PRIO_PROCESS, 0, 10);
#endif
        try {
            auto tracker = make();
            if (tracker) {
                Rate rate;
                Result out;
                std::unique_lock guard(lock);
                for (;;) {
                    wake.wait(guard, [&] { return pending || closing.load(); });
                    if (closing)
                        return;
                    guard.unlock();
                    auto start = std::chrono::steady_clock::now();
                    auto faces = tracker->read(frame);
                    for (unsigned i = 0; i < limit; ++i)
                        out.tracks[i].update(i < frame.faces ? faces[i] : Face{}, frame.time);
                    auto elapsed = std::chrono::steady_clock::now() - start;
                    out.costUs = unsigned(std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count());
                    rate.sample(out.costUs / 1000);
                    out.hz = rate.hz;
                    out.time = frame.time;
                    guard.lock();
                    latest = out;
                    pending = false;
                }
            }
        } catch (...) {
            // No exceptions cross the OBS or std::thread boundary.
        }
        std::lock_guard guard(lock);
        latest.failed = true;
    }

  public:
    explicit Worker(Factory make) : thread(&Worker::run, this, make) {}
    ~Worker()
    {
        {
            std::lock_guard guard(lock);
            closing = true;
        }
        wake.notify_one();
        thread.join();
    }
    bool read(Result &out)
    {
        std::unique_lock guard(lock, std::try_to_lock);
        if (!guard)
            return false;
        if (latest.time != out.time || latest.failed)
            out = latest;
        return !pending && !latest.failed;
    }
    bool offer(const uint8_t *pixels, unsigned stride, unsigned faces, uint64_t time)
    {
        std::unique_lock guard(lock, std::try_to_lock);
        if (!guard || pending || latest.failed)
            return false;
        frame.time = time;
        frame.faces = faces;
        for (unsigned y = 0; y < height; ++y)
            std::copy_n(pixels + stride * y, width * 4, frame.rgba.data() + width * y * 4);
        pending = true;
        guard.unlock();
        wake.notify_one();
        return true;
    }
};
} // namespace face
