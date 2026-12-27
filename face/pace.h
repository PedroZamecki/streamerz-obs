// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>

namespace face
{
// How a head and its picture are brought together. While the answer comes in the picture's own time, it is waited
// for and nothing is delayed. When it keeps coming too late, the camera is shown one picture later, or more, as far as
// that is allowed. Where it isn't, nobody waits, and the head is moved on from the last answer.
struct Pace {
    unsigned depth = 0, misses = 0, good = 0, turn = 0, need = 10;
    bool late = false;

    // What waits for an answer ends by 60% of OBS's own time for a picture: 20 ms of 33, or 10 of 17. The rest is for
    // all else that OBS draws in it.
    static uint64_t deadline(uint64_t began, uint64_t tick, uint64_t period)
    {
        return std::min(began + period / 2, tick + period * 3 / 5);
    }
    static unsigned allowed(uint64_t period, unsigned ms, unsigned most = 3)
    {
        // A picture of 33.3 ms fits in 33.
        return period ? unsigned(std::min<uint64_t>(most, (ms + 1) * 1000000ull / period)) : 0;
    }
    // Whether to wait for this picture's answer. Once they came too late, only some find out if that is over.
    bool waits() { return !(depth || late) || ++turn % 6 == 0; }
    void waited(bool there, unsigned cap)
    {
        if (depth || late) {
            good = there ? good + 1 : 0;
            // Each time a delay ends too early the next one stays twice as long, so the camera doesn't go to and fro.
            // Nobody sees the end of a wait that delayed nothing.
            if (good >= (late ? 5 : need)) {
                auto next = late ? need : std::min(need * 2, 320u);
                *this = {};
                need = next;
            }
        } else if (missed(there)) {
            depth = std::min(1u, cap);
            late = !depth;
        }
    }
    // Held back: whether the answer was there when its picture was shown. With no more delay to give, the computer is
    // too slow for this until most are in time again.
    void held(bool there, unsigned cap)
    {
        // A late one shows the last picture again. The sound waits as long as the camera, so with room for more delay
        // one in ten is already too many.
        if (missed(there, depth < cap ? 9 : 2)) {
            if ((late = depth >= cap))
                misses = 12;
            else
                ++depth;
        } else if (!misses)
            late = false;
    }

  private:
    // Six late ones in a row, or for longer more than one for each `weight` in time. One hiccup changes nothing.
    bool missed(bool there, unsigned weight = 2)
    {
        if (there)
            misses -= misses > 0;
        else if ((misses += weight) >= 6 * weight) {
            misses = 0;
            return true;
        }
        return false;
    }
};
} // namespace face
