// SPDX-License-Identifier: GPL-2.0-or-later
// A drawn head that speaks: at every whole second its mouth opens and the corner of the picture flashes, for a tenth of
// a second. A microphone that beeps at the same moments is its voice.
#pragma once
#include "head.h"
#include <atomic>
#include <vector>

namespace speaker
{
constexpr unsigned w = 640, h = 360, seconds = 4;
inline bool speaks(unsigned i, unsigned fps)
{
    return i % fps * 10 < fps;
}
// Four seconds of it, red, green, blue and alpha, a byte each.
inline std::vector<std::vector<uint32_t>> film(unsigned fps)
{
    std::vector<std::vector<uint32_t>> all(size_t(fps) * seconds);
    std::atomic<unsigned> next{0};
    std::vector<std::thread> hands;
    for (unsigned n = 0; n < 4; ++n)
        hands.emplace_back([&] {
            for (unsigned i; (i = next++) < all.size();) {
                fixture::Head head;
                const float t = float(i) / float(fps) * 6.2831853f / seconds;
                head.cx += .06f * std::sin(t);
                head.yaw = .25f * std::sin(t);
                head.open = speaks(i, fps) ? .9f : 0;
                all[i] = head.pixels(w, h);
                for (unsigned y = 0; y < h / 8; ++y)
                    std::fill_n(all[i].begin() + y * w, w / 8, speaks(i, fps) ? 0xffffffff : 0xff000000);
            }
        });
    for (auto &one : hands)
        one.join();
    return all;
}
} // namespace speaker
