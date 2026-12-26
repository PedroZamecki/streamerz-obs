// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "tracking.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <ctime>
#include <sys/resource.h>
#endif

namespace face
{
struct Result {
    std::array<Motion, limit> tracks{};
    std::array<Crop, limit> next{};
    uint64_t time = 0, took = 0;
    Rate rate;
    unsigned costUs = 0;
    float light = 0;
    bool failed = false;
};

inline double thread_ms()
{
#ifdef _WIN32
    FILETIME a, b, kernel, user;
    GetThreadTimes(GetCurrentThread(), &a, &b, &kernel, &user);
    auto ticks = [](FILETIME t) { return (uint64_t(t.dwHighDateTime) << 32) + t.dwLowDateTime; };
    return double(ticks(kernel) + ticks(user)) * .0001;
#else
    timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return double(t.tv_sec) * 1e3 + double(t.tv_nsec) * 1e-6;
#endif
}

// Single input slot. Never queue a picture behind a slow inference. The graphics
// thread only tries a lock, and never holds one while the tracker runs.
class Worker
{
    Frame frame;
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
        setpriority(PRIO_PROCESS, 0, 5);
#endif
        try {
            auto tracker = make();
            if (tracker) {
                float mean = 5;
                Result out;
                std::unique_lock guard(lock);
                for (;;) {
                    wake.wait(guard, [&] { return pending || closing.load(); });
                    if (closing)
                        return;
                    guard.unlock();
                    auto start = std::chrono::steady_clock::now();
                    auto spent = thread_ms();
                    auto seen = tracker->read(frame);
                    for (unsigned i = 0; i < limit; ++i)
                        out.tracks[i].update(i < frame.faces ? seen.faces[i] : Face{}, frame.time);
                    out.next = seen.next;
                    out.light = seen.light > 0 ? seen.light : out.light;
                    auto wall = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
                    // The clock of a thread may move in steps of 16 ms, so its mean over some looks is taken.
                    mean += (float(thread_ms() - spent) - mean) * .1f;
                    out.costUs = unsigned(mean * 1000);
                    out.rate.sample(mean, wall, std::thread::hardware_concurrency());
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
    // Copies the small picture in, or says no when the last one is still being looked at.
    bool offer(const uint8_t *pixels, unsigned stride, const Frame &about)
    {
        std::unique_lock guard(lock, std::try_to_lock);
        if (!guard || pending || latest.failed)
            return false;
        auto kept = std::move(frame.pixels);
        frame = about;
        frame.pixels = std::move(kept);
        const unsigned rows = Frame::rows(about.faces), pitch = crop_size * 4;
        frame.pixels.resize(size_t(rows) * pitch);
        // Skip the unused detector strip on tracked pictures. Its offset stays fixed for the models.
        unsigned first = about.wide.side > 0 ? 0 : wide_size;
        if (stride == pitch)
            std::copy_n(pixels + first * pitch, (rows - first) * pitch, frame.pixels.data() + first * pitch);
        else
            for (unsigned y = first; y < rows; ++y)
                std::copy_n(pixels + size_t(stride) * y, pitch, frame.pixels.data() + size_t(y) * pitch);
        pending = true;
        guard.unlock();
        wake.notify_one();
        return true;
    }
};
} // namespace face
