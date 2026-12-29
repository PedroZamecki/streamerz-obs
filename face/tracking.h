// SPDX-License-Identifier: GPL-2.0-or-later
// What the tracker finds and how it moves. Nothing here knows about OBS or the models.
#pragma once
#include "mesh.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace face
{
constexpr unsigned limit = 3, points = 478, crop_size = 256, wide_size = 128;

struct Point {
    float x = 0, y = 0, z = 0;
    Point operator+(Point b) const { return {x + b.x, y + b.y, z + b.z}; }
    Point operator-(Point b) const { return {x - b.x, y - b.y, z - b.z}; }
    Point operator*(float k) const { return {x * k, y * k, z * k}; }
    float dot(Point b) const { return x * b.x + y * b.y + z * b.z; }
    Point cross(Point b) const { return {y * b.z - z * b.y, z * b.x - x * b.z, x * b.y - y * b.x}; }
    float length() const { return std::sqrt(dot(*this)); }
};

// A turned square of the camera picture, in its pixels.
struct Crop {
    float x = 0, y = 0, side = 0, angle = 0;
    // From fractions of the square, centred on zero.
    Point map(float u, float v) const
    {
        float c = std::cos(angle) * side, s = std::sin(angle) * side;
        return {x + c * u - s * v, y + s * u + c * v, 0};
    }
};

// What the graphics card cut out of one camera picture: every face that is followed at full detail, and the
// whole picture, small, while there is a face to look for.
struct Frame {
    uint64_t time = 0;
    unsigned w = 0, h = 0, faces = 1;
    bool expressions = false;
    unsigned smoothing = 50;
    Crop wide;
    std::array<Crop, limit> crops{};
    std::vector<uint8_t> pixels;
    // What the graphics card found in them already, when it runs the models. No pixels then.
    std::vector<float> found;
    static constexpr unsigned rows(unsigned faces) { return wide_size + faces * crop_size; }
    const uint8_t *crop(unsigned i) const { return pixels.data() + size_t(wide_size + i * crop_size) * crop_size * 4; }
};

// Where the card leaves each thing, in places of four numbers.
struct Found {
    static constexpr unsigned presence = (points * 3 + 3) / 4, light = presence + 1, scores = light + 1, face = scores + 13, wide = limit * face,
                              score16 = wide, score8 = score16 + 256, box16 = score8 + 128, box8 = box16 + 2048,
                              all = box8 + 1536;
    // No points for a missing crop, and no expression scores unless requested.
    template<class Copy> static void each(const Frame &frame, Copy copy)
    {
        for (unsigned i = 0; i < frame.faces; ++i)
            if (frame.crops[i].side > 0)
                copy(i * face, i * face + (frame.expressions ? face : scores));
    }
};

// The points the expression model was trained on, in its order.
constexpr unsigned short told[] = {
    0,   1,   4,   5,   6,   7,   8,   10,  13,  14,  17,  21,  33,  37,  39,  40,  46,  52,  53,  54,  55,
    58,  61,  63,  65,  66,  67,  70,  78,  80,  81,  82,  84,  87,  88,  91,  93,  95,  103, 105, 107, 109,
    127, 132, 133, 136, 144, 145, 146, 148, 149, 150, 152, 153, 154, 155, 157, 158, 159, 160, 161, 162, 163,
    168, 172, 173, 176, 178, 181, 185, 191, 195, 197, 234, 246, 249, 251, 263, 267, 269, 270, 276, 282, 283,
    284, 285, 288, 291, 293, 295, 296, 297, 300, 308, 310, 311, 312, 314, 317, 318, 321, 323, 324, 332, 334,
    336, 338, 356, 361, 362, 365, 373, 374, 375, 377, 378, 379, 380, 381, 382, 384, 385, 386, 387, 388, 389,
    390, 397, 398, 400, 402, 405, 409, 415, 454, 466, 468, 469, 470, 471, 472, 473, 474, 475, 476, 477};
static_assert(sizeof(told) / sizeof(*told) == 146);

enum Expression { Mouth, Brows, Smile, Blink, WinkLeft, WinkRight, Kiss, Count };
constexpr const char *names[] = {"mouth", "brows", "smile", "blink", "wink_left", "wink_right", "kiss"};

// Points in pixels of the camera picture: right, down, and to the camera. A new face gets a new serial, so it never
// takes over the movement of the last one.
struct Face {
    unsigned serial = 0;
    std::array<Point, points> at{};
    std::array<float, Count> scores{};
};
struct Seen {
    std::array<Face, limit> faces{};
    // Places a face was found at, to be cut out next.
    std::array<Crop, limit> next{};
    float light = 0;
    unsigned expressionUs = 0;
};
struct Tracker {
    virtual ~Tracker() = default;
    virtual Seen read(const Frame &frame) = 0;
};
using Factory = std::unique_ptr<Tracker> (*)();

struct Turn {
    float w = 1, x = 0, y = 0, z = 0;
    Turn operator*(Turn b) const
    {
        return {w * b.w - x * b.x - y * b.y - z * b.z, w * b.x + x * b.w + y * b.z - z * b.y,
                w * b.y - x * b.z + y * b.w + z * b.x, w * b.z + x * b.y - y * b.x + z * b.w};
    }
    Turn back() const { return {w, -x, -y, -z}; }
    Point operator*(Point p) const
    {
        Point q{x, y, z}, t = q.cross(p) * 2;
        return p + t * w + q.cross(t);
    }
    // As an axis times an angle in radians, the short way round.
    Point angles() const
    {
        float n = std::sqrt(x * x + y * y + z * z), side = w < 0 ? -1.f : 1.f;
        return Point{x, y, z} * (n < 1e-6f ? 2 * side : 2 * std::atan2(n, w * side) * side / n);
    }
    static Turn from(Point a)
    {
        float n = a.length(), k = n < 1e-6f ? .5f : std::sin(n / 2) / n;
        return {std::cos(n / 2), a.x * k, a.y * k, a.z * k};
    }
};

// Where the head is: from centimetres on the canonical head (right, up, to the camera, as mesh.h) to pixels.
struct Pose {
    Turn turn;
    float scale = 0; // pixels in a centimetre
    Point origin;    // pixels: right, down, to the camera
    struct Basis {
        Point x, y, z, origin;
        Point at(Point p) const { return {origin.x + x.x * p.x + y.x * p.y + z.x * p.z, origin.y - (x.y * p.x + y.y * p.y + z.y * p.z), origin.z + x.z * p.x + y.z * p.y + z.z * p.z}; }
        Point local(Point p) const
        {
            float dx = p.x - origin.x, dy = origin.y - p.y, dz = p.z - origin.z;
            return {x.x * dx + y.x * dy + z.x * dz, x.y * dx + y.y * dy + z.y * dz, x.z * dx + y.z * dy + z.z * dz};
        }
    };
    Basis basis(bool inverse = false) const
    {
        Turn t = inverse ? turn.back() : turn;
        float k = inverse ? 1 / scale : scale;
        return {t * Point{k, 0, 0}, t * Point{0, k, 0}, t * Point{0, 0, k}, origin};
    }
    Point at(Point p) const
    {
        p = turn * p * scale;
        return {origin.x + p.x, origin.y - p.y, origin.z + p.z};
    }
    Point local(Point p) const
    {
        p = p - origin;
        return turn.back() * Point{p.x, -p.y, p.z} * (1 / scale);
    }
};
inline Point canonical(unsigned i)
{
    return {mesh_vertices[i * 5], mesh_vertices[i * 5 + 1], mesh_vertices[i * 5 + 2]};
}

// The turn, scale and place that lay the canonical head best over the points (Horn, 1987), trusting each point as
// much as the model's makers do.
inline Pose solve(const std::array<Point, points> &at)
{
    Point a, b;
    float total = 0;
    for (auto h : mesh_holds) {
        a = a + canonical(h.point) * h.weight;
        b = b + at[h.point] * h.weight;
        total += h.weight;
    }
    a = a * (1 / total);
    b = b * (1 / total);
    float s[3][3]{}, size = 0;
    for (auto h : mesh_holds) {
        auto p = canonical(h.point) - a, q = at[h.point] - b;
        float from[]{p.x, p.y, p.z}, to[]{q.x, -q.y, q.z};
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                s[i][j] += h.weight * from[i] * to[j];
        size += h.weight * p.dot(p);
    }
    float n[4][4] = {{s[0][0] + s[1][1] + s[2][2], s[1][2] - s[2][1], s[2][0] - s[0][2], s[0][1] - s[1][0]},
                     {0, s[0][0] - s[1][1] - s[2][2], s[0][1] + s[1][0], s[2][0] + s[0][2]},
                     {0, 0, s[1][1] - s[0][0] - s[2][2], s[1][2] + s[2][1]},
                     {0, 0, 0, s[2][2] - s[0][0] - s[1][1]}};
    float v[4][4]{};
    for (int i = 0; i < 4; ++i) {
        v[i][i] = 1;
        for (int j = 0; j < i; ++j)
            n[i][j] = n[j][i];
    }
    // The largest eigenvector by Jacobi rotations: a few sweeps are exact for a float.
    for (int sweep = 0; sweep < 8; ++sweep)
        for (int p = 0; p < 3; ++p)
            for (int q = p + 1; q < 4; ++q) {
                if (std::abs(n[p][q]) < 1e-12f)
                    continue;
                float t = .5f * std::atan2(2 * n[p][q], n[q][q] - n[p][p]), c = std::cos(t), d = std::sin(t);
                for (int k = 0; k < 4; ++k) {
                    float x = n[k][p], y = n[k][q];
                    n[k][p] = c * x - d * y;
                    n[k][q] = d * x + c * y;
                }
                for (int k = 0; k < 4; ++k) {
                    float x = n[p][k], y = n[q][k];
                    n[p][k] = c * x - d * y;
                    n[q][k] = d * x + c * y;
                    x = v[k][p], y = v[k][q];
                    v[k][p] = c * x - d * y;
                    v[k][q] = d * x + c * y;
                }
            }
    int best = 0;
    for (int i = 1; i < 4; ++i)
        if (n[i][i] > n[best][best])
            best = i;
    Pose pose;
    pose.turn = {v[0][best], v[1][best], v[2][best], v[3][best]};
    float along = 0;
    for (auto h : mesh_holds) {
        auto q = at[h.point] - b;
        along += h.weight * (pose.turn * (canonical(h.point) - a)).dot({q.x, -q.y, q.z});
    }
    pose.scale = size > 0 ? along / size : 0;
    auto c = pose.turn * a * pose.scale;
    pose.origin = {b.x - c.x, b.y + c.y, b.z - c.z};
    return pose;
}

// The square to cut out for a face: half as wide again as its points, level with its eyes.
inline Crop region(const std::array<Point, points> &at)
{
    auto eyes = at[263] - at[33];
    float angle = std::atan2(eyes.y, eyes.x), c = std::cos(angle), s = std::sin(angle);
    float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
    for (auto p : at) {
        float x = c * p.x + s * p.y, y = c * p.y - s * p.x;
        x0 = std::min(x0, x);
        x1 = std::max(x1, x);
        y0 = std::min(y0, y);
        y1 = std::max(y1, y);
    }
    float x = (x0 + x1) / 2, y = (y0 + y1) / 2;
    return {c * x - s * y, s * x + c * y, 1.5f * std::max(x1 - x0, y1 - y0), angle};
}

// Where to look for a face, picture after picture: all of it, and in between a square of its height, where a face far
// from the camera is large enough to be found.
inline Crop search(unsigned w, unsigned h, unsigned turn)
{
    float whole = float(std::max(w, h)), part = float(std::min(w, h)), x = float(w) / 2, y = float(h) / 2;
    if (turn % 2 == 0 || w == h)
        return {x, y, whole, 0};
    float to = float((turn / 2 + 1) % 3) - 1;
    return w > h ? Crop{x + to * (whole - part) / 2, y, part, 0} : Crop{x, y + to * (whole - part) / 2, part, 0};
}

inline float ease(float dt, float hz)
{
    float x = 6.2831853f * dt * hz;
    return x / (1 + x);
}
// One Euro (Casiez, 2012): steady when still, quick when moving. Values are centimetres or alike.
struct Euro {
    float value = 0, speed = 0;
    void reset(float v) { *this = {v, 0}; }
    void step(float v, float dt, float still, float follow, float speeds)
    {
        speed += ((v - value) / dt - speed) * ease(dt, speeds);
        value += (v - value) * ease(dt, still + follow * std::abs(speed));
    }
};

// The movement of the head and of the skin on it are smoothed apart. The head's place comes from many points, so
// it needs little smoothing and hardly lags; a single point trembles more, but moves little on the head.
struct Motion {
    unsigned serial = 0, active = 0;
    uint64_t time = 0;
    std::array<float, Count> scores{};
    Pose pose;
    Point drift, spin; // pixels and radians in a second
    float growth = 0;
    std::array<std::array<Euro, 3>, points> skin{};

    void update(const Face &next, uint64_t now, unsigned smoothing = 50)
    {
        unsigned before = active;
        float dt = float(now - time) * 1e-9f;
        time = now;
        if (!next.serial) {
            serial = active = 0;
            return;
        }
        auto raw = solve(next.at);
        if (next.serial != serial || dt > .3f || dt <= 0) {
            pose = raw;
            drift = spin = {};
            growth = 0;
            before = 0;
            auto inv = raw.basis(true);
            for (unsigned i = 0; i < points; ++i) {
                auto p = inv.local(next.at[i]);
                skin[i][0].reset(p.x);
                skin[i][1].reset(p.y);
                skin[i][2].reset(p.z);
            }
            serial = next.serial;
        } else {
            // From where the last speed says it should be by now, towards where it is.
            auto expected = ahead(dt);
            auto response = 50.f / std::max(1u, smoothing);
            auto pull = [&](float cm, float turned) {
                return 1 - std::exp(-dt * response * (14 + 160 * cm + 210 * turned));
            };
            auto off = raw.origin - expected.origin;
            auto twist = (raw.turn * expected.turn.back()).angles();
            float grown = std::log(raw.scale / expected.scale);
            float pulled = pull(off.length() / raw.scale + 8 * std::abs(grown), twist.length() * 5);
            float learn = pulled * pulled / (1.7f - .7f * pulled);
            pose.origin = expected.origin + off * pulled;
            pose.turn = Turn::from(twist * pulled) * expected.turn;
            pose.scale = expected.scale * std::exp(grown * pulled);
            drift = drift + off * (learn / dt);
            spin = spin + twist * (learn / dt);
            growth += grown * learn / dt;
            auto inv = raw.basis(true);
            const float invDt = 1.f / dt, speedEase = ease(dt, 3.f), kBase = 6.2831853f * dt * response,
                        kFollow = 2.5f * kBase;
            for (unsigned i = 0; i < points; ++i) {
                auto p = inv.local(next.at[i]);
                float v[]{p.x, p.y, p.z};
                for (int k = 0; k < 3; ++k) {
                    auto &e = skin[i][k];
                    e.speed += ((v[k] - e.value) * invDt - e.speed) * speedEase;
                    float x = kBase + kFollow * std::abs(e.speed);
                    e.value += (v[k] - e.value) * (x / (1 + x));
                }
            }
        }
        scores = next.scores;
        active = 0;
        // Starts at the first, ends under the second, so it doesn't flicker in between.
        constexpr float on[Count] = {.38f, .50f, .50f, .45f, .16f, .16f, .60f},
                        off[Count] = {.24f, .36f, .34f, .32f, .10f, .10f, .40f};
        for (unsigned i = 0; i < Count; ++i)
            if (scores[i] >= ((before >> i & 1) ? off[i] : on[i]))
                active |= 1u << i;
    }

    // How fast anything a look sits on moves, in centimetres a second: the head, its turn, the mouth and the eyes.
    float speed() const
    {
        if (!serial)
            return 0;
        float most = std::max(drift.length() / pose.scale, spin.length() * 8);
        for (auto group : {std::array<unsigned, 4>{13, 14, 61, 291}, {159, 145, 386, 374}, {17, 0, 105, 334}}) {
            float sum = 0;
            for (auto i : group)
                sum += std::hypot(skin[i][0].speed, skin[i][1].speed) / 4;
            most = std::max(most, sum);
        }
        return most;
    }

    // Where the head is at a moment after the last result, following its speed for a little while only.
    Pose ahead(float dt) const
    {
        dt = std::clamp(dt, 0.f, .12f);
        Pose p = pose;
        p.origin = p.origin + drift * dt;
        p.turn = Turn::from(spin * dt) * p.turn;
        p.scale *= std::exp(growth * dt);
        return p;
    }
    // A head that left goes on the way it went, so nothing hangs in the air where it was last seen.
    Pose leave(Pose from, float dt) const
    {
        from.origin = from.origin + drift * dt;
        return from;
    }
    Pose head(uint64_t now) const { return ahead(now > time ? float(now - time) * 1e-9f : 0); }
    Point on(unsigned i) const { return {skin[i][0].value, skin[i][1].value, skin[i][2].value}; }
};

enum class Quality { Automatic, Fastest, Lightest, Glued };
constexpr const char *qualities[] = {"automatic", "fastest", "lightest", "glued"};

// How often to look, from what a look costs here: a small share of the processor, less when it is short of time.
struct Rate {
    static constexpr unsigned steps[] = {5, 10, 15, 20, 30, 60};
    unsigned step = 2, good = 0;
    float took = 0; // mean of `wall`: one slow look says little
    unsigned hz() const { return steps[step]; }
    // On the graphics card a look costs the processor next to nothing, so it doesn't decide how often.
    // Automatic looks less often at a face that holds still.
    unsigned target(Quality mode, bool card = false, bool calm = false) const
    {
        if (mode == Quality::Lightest)
            return card ? 10 : std::min(10u, hz());
        if (mode == Quality::Fastest || mode == Quality::Glued)
            return 60;
        return std::min(calm ? 15u : 60u, card ? 30u : hz());
    }
    // `cpu` is the work itself, `wall` what it took with other programs in the way.
    void sample(float cpu, float wall, unsigned threads)
    {
        took = took > 0 ? took + (wall - took) * .15f : wall;
        auto fits = [&](unsigned hz, float slack) {
            // Spend at most 6% of all cores on higher rates. That is every picture of a webcam on a small machine too,
            // where a look costs little. It never goes for 60 there.
            if (hz > 30 && threads <= 4)
                return false;
            auto budget = (hz > 20 ? 60.f : 50.f) * float(std::clamp(threads, 2u, 12u));
            return cpu * float(hz) < budget * slack && took * float(hz) < 700 * slack;
        };
        if (!fits(hz(), 1)) {
            if (step)
                --step;
            good = 0;
        } else if (step + 1 < std::size(steps) && fits(steps[step + 1], .75f)) {
            if (++good >= hz()) {
                ++step;
                good = 0;
            }
        } else {
            good = 0;
        }
    }
};
} // namespace face
