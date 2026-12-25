// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>

namespace face
{
constexpr unsigned width = 320, height = 180, limit = 3;
struct Frame {
    uint64_t time;
    unsigned faces;
    std::array<uint8_t, width * height * 4> rgba;
};

struct Point {
    float x = 0, y = 0, z = 0;
    Point operator+(Point b) const { return {x + b.x, y + b.y, z + b.z}; }
    Point operator-(Point b) const { return {x - b.x, y - b.y, z - b.z}; }
    Point operator*(float k) const { return {x * k, y * k, z * k}; }
    float length() const { return std::sqrt(x * x + y * y + z * z); }
};

// Points use fractions of the original frame. The tracker gives each occupied slot
// a new serial on acquisition so a new face never inherits the last one's motion.
enum Expression {
    Mouth,
    Brows,
    Smile,
    Blink,
    Count
};
constexpr const char *names[] = {"mouth", "brows", "smile", "blink"};
struct Face {
    unsigned serial = 0;
    std::array<Point, 478> points{};
    std::array<float, Count> scores{};
    unsigned active = 0;
};
using Faces = std::array<Face, limit>;
struct Tracker {
    virtual ~Tracker() = default;
    virtual Faces read(const Frame &frame) = 0;
};
using Factory = std::unique_ptr<Tracker> (*)();

inline float alpha(float dt, float hz)
{
    float x = 6.2831853f * dt * hz;
    return x / (1 + x);
}

struct Motion {
    Face smooth;
    std::array<Point, 478> velocity{};
    uint64_t time = 0;

    unsigned update(const Face &next, uint64_t now)
    {
        unsigned before = smooth.active;
        float dt = float(now - time) * 1e-9f;
        time = now;
        if (!next.serial || next.serial != smooth.serial || dt > .25f || dt <= 0) {
            smooth = next;
            velocity = {};
            before = 0;
        } else {
            // One Euro, in frame units per second. Differentiate the residual
            // to follow movement quickly while keeping a still edge steady.
            for (size_t i = 0; i < velocity.size(); ++i) {
                auto delta = next.points[i] - smooth.points[i];
                auto &v = velocity[i];
                v = v + (delta * (1 / dt) - v) * alpha(dt, 3);
                float gain = alpha(dt, 1.2f + 35 * v.length());
                smooth.points[i] = smooth.points[i] + delta * gain;
            }
            smooth.scores = next.scores;
        }
        smooth.active = 0;
        for (unsigned i = 0; i < Count; ++i)
            if (next.serial && next.scores[i] >= ((before >> i & 1) ? .38f : .65f))
                smooth.active |= 1u << i;
        return smooth.active & ~before;
    }

    Point at(size_t i, uint64_t now) const
    {
        // Cap both extrapolation time and displacement when a result is late.
        auto v = velocity[i];
        float dt = float(now > time ? now - time : 0) * 1e-9f;
        return smooth.points[i] + v * std::min({dt, .067f, .045f / (.001f + v.length())});
    }
};

struct Rate {
    unsigned hz = 15, good = 0;
    void sample(unsigned ms)
    {
        if (ms * hz > 500 && hz > 5) {
            hz = std::max(5u, hz / 2);
            good = 0;
        } else if (ms * std::min(30u, hz * 2) < 200) {
            if (++good == 60) {
                hz = std::min(30u, hz * 2);
                good = 0;
            }
        } else {
            good = 0;
        }
    }
};
} // namespace face
