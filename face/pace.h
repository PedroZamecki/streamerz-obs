// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>

namespace face
{
// How a head and its picture are brought together. While the answer comes in the picture's own time, it is waited
// for and nothing is delayed. When it keeps coming too late, the camera is shown one picture later, or two, as far as
// that is allowed. Otherwise nobody waits, and the head is moved on from the last answer.
struct Pace {
    unsigned depth = 0, misses = 0, good = 0, turn = 0, need = 15;
    bool late = false;

    // The wait has one limit, whatever is waited for: 10 ms, a third of a picture, or 60% of OBS's own time for it.
    static uint64_t deadline(uint64_t began, uint64_t tick, uint64_t period)
    {
        return std::min(began + std::min<uint64_t>(10000000, period / 3), tick + period * 3 / 5);
    }
    static unsigned allowed(uint64_t period, unsigned ms)
    {
        // A picture of 33.3 ms fits in 33.
        return period ? unsigned(std::min<uint64_t>(2, (ms + 1) * 1000000ull / period)) : 0;
    }
    // Whether to wait for this picture's answer. Once it was too late, only one in 15 finds out if that is over.
    bool waits() { return !(depth || late) || ++turn % 15 == 0; }
    void waited(bool there, unsigned cap)
    {
        if (depth || late) {
            good = there ? good + 1 : 0;
            // Each time it comes back too early it stays away twice as long, so the delay doesn't go to and fro.
            if (good >= need) {
                auto next = std::min(need * 2, 240u);
                *this = {};
                need = next;
            }
        } else if (missed(there)) {
            depth = std::min(1u, cap);
            late = !depth;
        }
    }
    // Held back: whether the answer was there when its picture was shown.
    void held(bool there, unsigned cap)
    {
        if (missed(there))
            depth = std::max(depth, std::min(depth + 1, cap));
    }

  private:
    // Six late ones in a row, or more than a third of them for longer. One hiccup changes nothing.
    bool missed(bool there)
    {
        if (there)
            misses -= misses > 0;
        else if ((misses += 2) >= 12) {
            misses = 0;
            return true;
        }
        return false;
    }
};
} // namespace face
