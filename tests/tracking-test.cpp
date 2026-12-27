// SPDX-License-Identifier: GPL-2.0-or-later
// The movement alone, without a model or a graphics card: exact points in, what is drawn out.
#include "tracking.h"
#include <cstdio>
#include <cstdlib>
using namespace face;
static void require(bool ok, const char *why)
{
    if (!ok) {
        fprintf(stderr, "Failed: %s\n", why);
        std::exit(1);
    }
}
static Face at(const Pose &pose, float grain = 0)
{
    static unsigned seed = 1;
    Face f;
    f.serial = 1;
    for (unsigned i = 0; i < points; ++i) {
        f.at[i] = pose.at(canonical(std::min(i, mesh_points - 1)));
        for (float *v : {&f.at[i].x, &f.at[i].y, &f.at[i].z}) {
            seed = seed * 1664525u + 1013904223u;
            *v += grain * (float(seed >> 8) / 16777216 - .5f) * 2;
        }
    }
    return f;
}
int main()
{
    // The pose comes back exactly, for any turn.
    for (float yaw : {-1.f, 0.f, .7f})
        for (float roll : {-2.f, 0.f, .5f}) {
            Pose p{Turn::from({0, 0, roll}) * Turn::from({.2f, yaw, 0}), 21, {600, 300, 5}};
            auto q = solve(at(p).at);
            float off = 0;
            for (unsigned i = 0; i < mesh_points; ++i)
                off = std::max(off, (p.at(canonical(i)) - q.at(canonical(i))).length());
            require(off < .05f, "the pose of exact points");
        }
    // Still with grain, then a quick movement, at 15 and 30 looks a second and drawn half a look later.
    for (unsigned hz : {15u, 30u}) {
        Motion m;
        const uint64_t step = 1000000000 / hz;
        uint64_t now = step;
        Pose p{{}, 17, {640, 400, 0}};
        double still = 0, moving = 0;
        Point last;
        for (unsigned i = 0; i < hz * 4; ++i, now += step) {
            m.update(at(p, 1), now);
            auto nose = m.head(now).at(m.on(1));
            if (i > hz)
                still += (nose - last).length() / (hz * 3 - 1);
            last = nose;
        }
        for (unsigned i = 0; i < hz * 2; ++i, now += step) {
            auto place = [&](float t) {
                Pose q = p;
                q.origin.x += 60 * std::sin(4 * t);
                q.turn = Turn::from({0, .4f * std::sin(3 * t), 0});
                return q;
            };
            float t = float(i) / float(hz);
            m.update(at(place(t), 1), now);
            auto then = place(t + .5f / float(hz));
            if (i > hz / 2)
                moving += (m.head(now + step / 2).at(m.on(1)) - then.at(canonical(1))).length() / (hz * 1.5 - 1);
        }
        printf("%u looks a second, 720p: still, %.2f px from look to look with 1 px of grain; moving, %.2f px off\n", hz, still, moving);
        require(still < .5 && moving < 5, "tremble and lag");
        m.update({}, now);
        require(!m.serial && !m.active, "lost");
        auto left = m.leave(m.pose, .1f);
        require((left.origin - m.pose.origin - m.drift * .1f).length() < .01f && m.drift.length() > 20, "goes on the way it went");
        m.update(at(p), now + step);
        require((m.head(now + step).at(m.on(1)) - p.at(canonical(1))).length() < .1f, "found again in one look");
    }
    // An expression starts high and ends low.
    Motion m;
    auto f = at({{}, 17, {640, 400, 0}});
    uint64_t now = 1;
    auto sample = [&](unsigned e, float value) {
        f.scores = {};
        f.scores[e] = value;
        m.update(f, now += 50000000);
        return m.active;
    };
    for (unsigned e = 0; e < Count; ++e) {
        require(!sample(e, .1f) && sample(e, .9f) == 1u << e, "an expression starts");
        bool steady = false;
        for (float v = .05f; v < .9f && !steady; v += .02f) {
            sample(e, 0);
            bool up = sample(e, v);
            sample(e, .9f);
            steady = !up && sample(e, v);
        }
        require(steady && !sample(e, 0), "an expression doesn't flicker");
    }
    // A slow computer looks less often, and more again when it can.
    Rate r;
    for (int i = 0; i < 100; ++i)
        r.sample(40, 60, 4);
    require(r.hz() == 5, "slower");
    for (int i = 0; i < 400; ++i)
        r.sample(12, 14, 12);
    require(r.hz() == 30, "every picture of a camera of 30, on the processor alone");
    for (int i = 0; i < 400; ++i)
        r.sample(1, 2, 12);
    require(r.hz() == 60 && r.target(Quality::Lightest) == 10, "camera rate when it fits");
    require(r.target(Quality::Automatic, true) == 30 && r.target(Quality::Automatic, true, true) == 15 &&
                r.target(Quality::Fastest, true, true) == 60 && r.target(Quality::Lightest, true) == 10, "rates on the card, and of a still head");
    for (int i = 0; i < 400; ++i)
        r.sample(1, 2, 4);
    require(r.hz() == 30 && r.target(Quality::Fastest) == 60, "every picture of a camera of 30 on four threads, and no more");
    for (int i = 0; i < 400; ++i)
        r.sample(9, 11, 4);
    require(r.hz() == 20, "a look that costs four threads more is taken less often");
    Rate busy;
    for (int i = 0; i < 100; ++i)
        busy.sample(5, 120, 12);
    require(busy.hz() == 5, "gives way to other programs");
    // The whole picture and each part of it are looked at in turn.
    bool whole = false, left = false, right = false;
    for (unsigned i = 0; i < 6; ++i) {
        auto c = search(1280, 720, i);
        whole |= c.side == 1280;
        left |= c.side == 720 && c.x == 360;
        right |= c.side == 720 && c.x == 920;
    }
    require(whole && left && right, "looks everywhere");
}
