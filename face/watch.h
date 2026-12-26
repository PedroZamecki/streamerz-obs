// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <obs-module.h>

namespace face
{
// How a camera really does: its pictures in a second, and how far what OBS shows is behind what the camera gave.
// Counted in OBS's own tick, without a thread, a timer or a look at the picture.
//
// OBS plays the pictures of a buffered camera by their own times. After a hiccup it stays that much behind, for as
// long as the camera is open: hiding it or turning it off and on changes nothing (tests/camera.h).
struct Watch {
    static constexpr uint64_t second = 1000000000, none = UINT64_MAX;
    static constexpr unsigned behind = 150;
    std::atomic<unsigned> fps{0}, age{0}, late{0}, caught{0};
    // Whether a whole second was counted.
    std::atomic<bool> known{false};
    // Whether `age` is all of it: seen since the camera was opened, or since the pictures that waited were dropped.
    std::atomic<bool> whole{false};
    std::atomic<bool> dropped{false};

    uint64_t began = 0, last = 0, offset = 0, floor = none, best = none;
    unsigned count = 0, lagged = 0, slow = 0;

    void sample(uint64_t now, uint64_t stamp, unsigned lag)
    {
        if (!began) {
            began = now;
            lagged = lag;
        }
        if (stamp && stamp != last) {
            if (stamp < last)
                floor = none; // The camera was opened again.
            if (floor == none)
                whole = stamp < second || now - stamp < 5 * second;
            count += last != 0;
            last = stamp;
            offset = now > stamp ? now - stamp : 0;
            // Some cameras count from when they were opened: then only what is added since can be known.
            if (floor == none)
                floor = offset < 5 * second ? 0 : offset;
            floor = std::min(floor, offset);
            best = std::min(best, offset - floor);
        }
        if (auto passed = now - began; passed >= second) {
            fps = unsigned((count * second + passed / 2) / passed);
            late = lag >= lagged ? lag - lagged : 0;
            // The least of a second: one picture that came late is no delay.
            age = best == none ? 0 : unsigned(best / 1000000);
            slow = age >= behind ? slow + 1 : 0;
            known = true;
            began = now;
            lagged = lag;
            count = 0;
            best = none;
        }
    }
};

// Drops the pictures that wait in OBS: for one picture the camera is unbuffered, then as it was. Nothing is saved.
struct Flush {
    std::atomic<bool> asked{false};
    bool going = false, usual = false;
    uint64_t from = 0, since = 0;

    void step(obs_source_t *camera, Watch &watch, uint64_t now)
    {
        if (!going) {
            if (!asked.exchange(false))
                return;
            going = true;
            usual = obs_source_async_unbuffered(camera);
            from = watch.last;
            since = now;
            before = watch.offset;
            obs_source_set_async_unbuffered(camera, true);
        } else if (watch.last != from || now - since > Watch::second) {
            restore(camera);
            if (watch.last == from)
                return;
            watch.caught = unsigned((before > watch.offset ? before - watch.offset : 0) / 1000000);
            // As good as it gets, whatever its clock says.
            watch.whole = watch.dropped = true;
            watch.floor = watch.offset;
            watch.best = 0;
            watch.age = watch.slow = 0;
        }
    }
    void restore(obs_source_t *camera)
    {
        if (going)
            obs_source_set_async_unbuffered(camera, usual);
        going = false;
    }

  private:
    uint64_t before = 0;
};
} // namespace face
