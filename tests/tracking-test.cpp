// SPDX-License-Identifier: GPL-2.0-or-later
#include "tracking.h"
#include <cstdlib>
#include <cstdio>
using namespace face;
static void require(bool ok, const char *why)
{
    if (!ok) {
        fprintf(stderr, "Failed: %s\n", why);
        std::exit(1);
    }
}
int main()
{
    Motion m;
    Face f;
    f.serial = 1;
    constexpr uint64_t step = 66666667;
    double jitter = 0, lag = 0;
    for (unsigned i = 1; i <= 120; ++i) {
        f.points[1].x = .5f + (i % 2 ? 1 : -1) / 1280.f;
        m.update(f, i * step);
        if (i > 20)
            jitter += std::abs(m.at(1, i * step + step / 2).x - .5f);
    }
    jitter *= 1280. / 100;
    for (unsigned i = 121; i <= 180; ++i) {
        f.points[1].x = .2f + (i - 120) * .01f;
        m.update(f, i * step);
        if (i > 130)
            lag += std::abs(m.at(1, i * step + step / 2).x - f.points[1].x - .005f);
    }
    lag *= 1280. / 50;
    printf("Scripted 15 Hz, 720p, mean error: still %.3f px (input 1 px), moving %.3f px at 192 px/s\n", jitter, lag);
    require(jitter < .55 && lag < 4, "jitter and lag");
    for (unsigned e = 0; e < Count; ++e) {
        auto sample = [&](float value) {
            f.scores[e] = value;
            return m.update(f, m.time + step);
        };
        require(!sample(.5f) && sample(.8f) == (1u << e), "rising edge");
        require(!sample(.5f) && !sample(.8f) && !sample(.1f) && sample(.7f), "hysteresis");
        sample(0);
    }
    m.update({}, m.time + step);
    require(!m.smooth.serial && !m.smooth.active, "lost");
    m.update(f, m.time + step);
    require(m.at(1, m.time + step).x == f.points[1].x, "reacquire in one sample");
    Rate r;
    for (int i = 0; i < 100; ++i)
        r.sample(110);
    require(r.hz == 5, "back off");
    for (int i = 0; i < 300; ++i)
        r.sample(3);
    require(r.hz == 30, "recover");
}
