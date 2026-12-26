// SPDX-License-Identifier: GPL-2.0-or-later
// A drawn head, no real person: the canonical face mesh with a skull, hair, ears, neck and shoulders of its own.
// Each of its points is known exactly, for any turn, size, expression, skin and light.
#pragma once
#include "tracking.h"
#include <cstring>
#include <thread>

namespace fixture
{
using face::Point;
using face::Turn;

struct Rgb {
    float r = 0, g = 0, b = 0;
    Rgb operator*(float k) const { return {r * k, g * k, b * k}; }
    Rgb operator*(Rgb o) const { return {r * o.r, g * o.g, b * o.b}; }
    Rgb operator+(Rgb o) const { return {r + o.r, g + o.g, b + o.b}; }
    static Rgb hex(unsigned c) { return {float(c >> 16 & 255) / 255, float(c >> 8 & 255) / 255, float(c & 255) / 255}; }
};
inline Rgb mix(Rgb a, Rgb b, float t)
{
    return a * (1 - t) + b * t;
}
inline float step(float a, float b, float x)
{
    x = std::clamp((x - a) / (b - a), 0.f, 1.f);
    return x * x * (3 - 2 * x);
}
inline float grain(unsigned x, unsigned y, unsigned seed)
{
    unsigned n = x * 374761393u + y * 668265263u + seed * 2147483647u;
    n = (n ^ (n >> 13)) * 1274126177u;
    return float((n ^ (n >> 16)) & 65535) / 65535;
}

struct Head {
    // Radians: yaw to the right of the picture, pitch up, roll clockwise. The middle of the face as fractions of the
    // picture, and pixels in a centimetre for a picture 720 high.
    float yaw = 0, pitch = 0, roll = 0, cx = .5f, cy = .5f, scale = 17;
    // Expressions from 0 to 1.
    float open = 0, smile = 0, brows = 0, left = 0, right = 0, kiss = 0;
    unsigned skin = 0xe8b08e, hair = 0x3a2621, eyes = 0x4c7a66, shirt = 0x2f8f83;
    float light = 1, noise = 0, side = -.35f;
    bool glasses = false, hand = false, beard = false;
    bool portrait = false;
    void studio()
    {
        portrait = true;
        skin = 0xd59a76;
        hair = 0x261e28;
        eyes = 0x8f6541;
        shirt = 0x333440;
        side = -.52f;
        noise = .018f;
        smile = .32f;
    }
    int blur = 0;
    unsigned seed = 1;

    static Point canonical(unsigned i) { return face::canonical(i); }
    static float bell(float x, float y, float rx, float ry) { return std::exp(-(x * x / (rx * rx) + y * y / (ry * ry))); }

    // The skin moved by the expression, still on the canonical head.
    Point moved(unsigned i) const
    {
        auto p = canonical(i);
        float a = std::abs(p.x), s = p.x < 0 ? -1.f : 1.f;
        // The lower lip and the jaw, not the upper lip that lies beside it.
        static constexpr unsigned upper[] = {61,  185, 40,  39,  37,  0,   267, 269, 270, 409, 291, 76,  184, 74,
                                             73,  72,  11,  302, 303, 304, 408, 306, 62,  183, 42,  41,  38,  12,
                                             268, 271, 272, 407, 292, 78,  191, 80,  81,  82,  13,  312, 311, 310,
                                             415, 308};
        bool above = std::find(std::begin(upper), std::end(upper), i) != std::end(upper);
        float jaw = above ? 0 : step(-3.9f, -4.6f, p.y) * (1 - .55f * step(3.f, 7.5f, a));
        Point q = p;
        float turn = open * .30f * jaw, z = p.z + 2, y = p.y - 1;
        q.y = 1 + y * std::cos(turn) - z * std::sin(turn);
        q.z = -2 + z * std::cos(turn) + y * std::sin(turn);
        q.x *= 1 - .10f * open * bell(p.x, p.y + 4.4f, 4, 1.6f);
        float corner = bell(a - 2.5f, p.y + 4.4f, 1.3f, 1.2f);
        q.x += s * smile * (1.15f * corner + .3f * bell(a - 4, p.y + 2, 2.5f, 2.2f));
        q.y += smile * (.95f * corner + .55f * bell(a - 4, p.y + 1, 2, 2));
        q.z += smile * (.45f * bell(a - 4, p.y + .8f, 2, 2) - .4f * corner);
        float lips = bell(p.x, p.y + 4.4f, 3.2f, 1.7f);
        q.x *= 1 - .42f * kiss * lips;
        q.z += 1.f * kiss * bell(p.x, p.y + 4.4f, 2, 1.7f);
        q.y += brows * .95f * bell(a - 3.6f, p.y - 5, 3.4f, 1.5f);
        // The upper lid comes down on the lower one.
        float shut = p.x < 0 ? right : left, lid = eyelid(a);
        if (lid > -1 && p.y > lid && p.y < lid + 1.5f)
            q.y = p.y + shut * (lid + (p.y - lid) * .03f - p.y) * step(lid + 1.6f, lid + .9f, p.y);
        if (portrait) {
            float eye = bell(a - 3.2f, q.y - 2.6f, 2.2f, 1.2f);
            q.y += (q.y - 2.6f) * eye * .48f;
            q.x += s * (a - 3.2f) * eye * .15f;
            q.x *= 1 - .06f * step(-.8f, -6.f, q.y);
        }
        if (portrait && !above && q.y < -4.3f)
            q.y += .26f * bell(p.x, p.y + 4.65f, 1.9f, .6f);
        return q;
    }
    // Where the lower lid is, for a distance from the middle, or -1.
    static float eyelid(float a)
    {
        static constexpr unsigned lower[] = {362, 382, 381, 380, 374, 373, 390, 249, 263};
        for (int i = 0; i < 8; ++i) {
            auto p = canonical(lower[i]), q = canonical(lower[i + 1]);
            if (a >= p.x && a <= q.x)
                return p.y + (q.y - p.y) * (a - p.x) / std::max(q.x - p.x, 1e-4f);
        }
        return -1;
    }

    face::Pose pose(unsigned w, unsigned h) const
    {
        face::Pose p;
        p.turn = Turn::from({0, 0, -roll}) * Turn::from({0, yaw, 0}) * Turn::from({-pitch, 0, 0});
        p.scale = scale * float(h) / 720;
        // Turned about the middle of the head, not of the face.
        auto m = p.turn * Point{0, 0, -3} * p.scale;
        p.origin = {cx * float(w) - m.x, cy * float(h) + m.y, 0};
        return p;
    }
    static Point iris(float s) { return {s * 3.18f, 2.62f, 3.95f}; }
    face::Face truth(unsigned w, unsigned h) const
    {
        face::Face f;
        f.serial = 1;
        auto p = pose(w, h);
        for (unsigned i = 0; i < face::mesh_points; ++i)
            f.at[i] = p.at(moved(i));
        for (unsigned i = face::mesh_points; i < face::points; ++i) {
            float t = 1.5707963f * float((i - 468) % 5 - 1), r = (i - 468) % 5 ? .58f : 0;
            auto c = iris(i < 473 ? -1.f : 1.f);
            f.at[i] = p.at({c.x + r * std::cos(t), c.y + r * std::sin(t), c.z});
        }
        f.scores = {open, brows, smile, std::min(left, right), left - right, right - left, kiss};
        return f;
    }

    using Loop = std::vector<unsigned>;
    static bool inside(const Loop &loop, float x, float y)
    {
        bool in = false;
        for (size_t i = 0, j = loop.size() - 1; i < loop.size(); j = i++) {
            auto a = canonical(loop[i]), b = canonical(loop[j]);
            if ((a.y > y) != (b.y > y) && x < (b.x - a.x) * (y - a.y) / (b.y - a.y) + a.x)
                in = !in;
        }
        return in;
    }
    static float away(const Loop &loop, float x, float y, bool closed = true)
    {
        float best = 1e9f;
        for (size_t i = closed ? 0 : 1; i < loop.size(); ++i) {
            auto a = canonical(loop[i ? i - 1 : loop.size() - 1]), b = canonical(loop[i]);
            float dx = b.x - a.x, dy = b.y - a.y, n = dx * dx + dy * dy;
            float t = n > 0 ? std::clamp(((x - a.x) * dx + (y - a.y) * dy) / n, 0.f, 1.f) : 0;
            best = std::min(best, std::hypot(x - a.x - dx * t, y - a.y - dy * t));
        }
        return best;
    }

    // The colour of the face at a place on the canonical head, and how much it shines.
    Rgb paint(Point p, float &gloss) const
    {
        static const Loop outer{61,  146, 91,  181, 84,  17,  314, 405, 321, 375,
                                291, 409, 270, 269, 267, 0,   37,  39,  40,  185},
            inner{78, 95, 88, 178, 87, 14, 317, 402, 318, 324, 308, 415, 310, 311, 312, 13, 82, 81, 80, 191},
            eye{362, 382, 381, 380, 374, 373, 390, 249, 263, 466, 388, 387, 386, 385, 384, 398},
            brow{276, 283, 282, 295, 285, 336, 296, 334, 293, 300};
        auto base = Rgb::hex(skin);
        float a = std::abs(p.x);
        Rgb c = base;
        gloss = .16f;
        c = mix(c, c * Rgb{1.02f, .80f, .78f}, .55f * bell(a - 4.6f, p.y + .4f, 1.9f, 1.5f) + .35f * bell(p.x, p.y, 1.3f, 1));
        c = c * (1 - .20f * bell(a - 3.1f, p.y - 3.9f, 1.9f, .5f) - .12f * bell(a - 3.2f, p.y - 1.4f, 1.6f, .5f));
        if (beard)
            c = mix(c, Rgb::hex(hair), .75f * step(-2.2f, -4.2f, p.y + .06f * a * a * (a > 3 ? -1 : 0)) *
                                           (1 - .8f * bell(p.x, p.y + 4.5f, 2.2f, .9f)));
        // Sides of the nose, nostrils and the line from the nose to the mouth.
        c = c * (1 - .55f * bell(a - .72f, p.y + 1.72f, .42f, .20f));
        c = c * (1 - .16f * bell(a - 1.75f, p.y + 1.1f, .22f, .6f));
        if (portrait) {
            float browAt = 4.36f + .56f * (1 - std::pow((a - 3.85f) / 2.5f, 2.f)) - .3f * step(4, 5.7f, a);
            float fullness = step(1.05f, 1.8f, a) * step(5.95f, 3.9f, a);
            float edge = step(.38f, .12f, std::abs(p.y - browAt) + .24f * (1 - fullness));
            c = mix(c, Rgb::hex(hair), .92f * edge * step(1, 1.48f, a) * step(6.1f, 5.65f, a));
        } else if (inside(brow, a, p.y))
            c = mix(c, Rgb::hex(hair), .85f * step(0, .16f, away(brow, a, p.y)));
        if (inside(outer, p.x, p.y)) {
            if (inside(inner, p.x, p.y)) {
                gloss = .1f;
                // The jaw opens this thin strip: teeth above, dark below.
                float up = p.y - (canonical(14).y + .1f * a * a * .1f);
                return up > .30f && open + smile > .2f ? Rgb{.93f, .91f, .87f} : Rgb{.23f, .05f, .06f};
            }
            float d = std::min(away(outer, p.x, p.y), .3f) / .3f;
            c = mix(c, base * Rgb{.93f, .55f, .55f}, .35f + .6f * d);
            c = c * (1 - .35f * step(.12f, 0, away(inner, p.x, p.y)));
            gloss = .45f;
        }
        float shut = p.x < 0 ? right : left;
        if (inside(eye, a, p.y) && shut < .8f) {
            auto i = iris(1);
            float r = std::hypot(a - i.x, p.y - i.y), edge = away(eye, a, p.y);
            c = Rgb{.95f, .94f, .93f} * (.72f + .28f * step(0, .22f, edge));
            c = mix(Rgb::hex(eyes) * (.65f + 1.1f * r), c, step(.55f, .61f, r));
            c = mix(Rgb{.03f, .03f, .04f}, c, step(.22f, .27f, r));
            if (std::hypot(p.x - (p.x < 0 ? -1.f : 1.f) * i.x + .18f, p.y - i.y - .2f) < .11f)
                c = {1, 1, 1};
            if (portrait) {
                float x = p.x - std::copysign(i.x, p.x), y = (p.y - i.y - .05f) * 1.32f;
                r = std::hypot(x, y);
                float stria = std::sin(32 * std::atan2(y, x) + 3 * r);
                c = mix(Rgb::hex(eyes) * ((.85f - y * .6f + .07f * stria) * step(.74f, .5f, r)), c, step(.67f, .73f, r));
                c = mix(Rgb::hex(0x1c1420), c, step(.29f, .35f, r));
                c = c * (.87f + .13f * step(.48f, 0, y));
                c = mix(c, Rgb::hex(0xfff7ed), step(.16f, .09f, std::hypot(x + .2f, y - .2f)));
                c = mix(c, Rgb::hex(0xe4bc91), step(.08f, .03f, std::hypot(x - .28f, y + .24f)));
            }
            gloss = portrait ? .04f : .9f;
        }
        // Lashes on the upper lid, a softer line on the lower one, and the fold above.
        static const Loop lash{362, 398, 384, 385, 386, 387, 388, 466, 263};
        if (portrait && shut > .55f && a > 1.5f && a < 4.95f && p.y > 1.4f && p.y < 3.f) {
            float edge = eyelid(a) - p.y;
            float ink = step(.18f, .04f, std::abs(edge)) * step(.55f, .9f, shut);
            c = mix(c, Rgb::hex(0x281522), ink);
        }
        if (a > 1.4f && a < 5 && p.y > 1.4f && p.y < 4)
            c = mix(c, Rgb{.12f, .07f, .07f}, .9f * step(.13f, .05f, away(lash, a, p.y, false)));
        return c;
    }

    // Pictures are red, green, blue and full alpha, a byte each. `fine` samples each way for a smooth edge.
    std::vector<uint32_t> pixels(unsigned w, unsigned h, unsigned fine = 1) const
    {
        const unsigned W = w * fine, H = h * fine;
        std::vector<Rgb> colour(size_t(W) * H);
        std::vector<float> depth(colour.size(), -1e9f);
        auto place = pose(W, H);
        std::vector<Point> at(face::mesh_points), normal(face::mesh_points);
        for (unsigned i = 0; i < face::mesh_points; ++i)
            at[i] = moved(i);
        for (unsigned t = 0; t < face::mesh_triangles; ++t) {
            auto k = face::mesh_indices + t * 3;
            auto n = (at[k[1]] - at[k[0]]).cross(at[k[2]] - at[k[0]]);
            for (int j = 0; j < 3; ++j)
                normal[k[j]] = normal[k[j]] + n;
        }
        for (auto &n : normal)
            n = n * (1 / std::max(n.length(), 1e-6f));
        const Point lamp = Point{side, .45f, .82f} * (1 / Point{side, .45f, .82f}.length());
        auto shade = [&](Rgb c, Point n, float gloss) {
            float d = n.dot(lamp), wrap = std::max(0.f, (d + .45f) / 1.45f);
            Point half = lamp + Point{0, 0, 1};
            float spec = std::pow(std::max(0.f, n.dot(half * (1 / half.length()))), 38.f) * gloss;
            Rgb lit = c * (Rgb{.33f, .34f, .40f} * (.75f + .25f * n.y) + Rgb{.88f, .83f, .78f} * wrap);
            // Light through the skin at the edge of the shadow.
            lit = lit + c * Rgb{.13f, .03f, .02f} * std::exp(-d * d * 14);
            if (portrait) {
                float rimLight = std::pow(std::max(0.f, n.x * .93f + n.y * .35f), 4.f);
                return c * (Rgb{.55f, .51f, .55f} + Rgb{.66f, .68f, .64f} * wrap) +
                       Rgb{.32f, .18f, .12f} * spec + Rgb{.27f, .16f, .13f} * rimLight;
            }
            return lit + Rgb{1, .97f, .93f} * spec;
        };
        // The room.
        thread_local std::vector<Rgb> room;
        thread_local unsigned roomW;
        const bool kept = roomW == W && room.size() == colour.size();
        for (unsigned y = 0; y < H && !kept; ++y)
            for (unsigned x = 0; x < W; ++x) {
                float u = float(x) / W, v = float(y) / H;
                auto c = mix(Rgb::hex(0x59607c), Rgb::hex(0x2b2f42), .5f * v + .5f * u);
                c = c + Rgb{.16f, .13f, .1f} * bell(u - .2f, v - .2f, .25f, .3f);
                if (std::abs(u - .84f) < .07f && std::abs(v - .3f) < .16f)
                    c = Rgb::hex(0x6d5f86) * (.8f + .3f * v);
                if (v > .82f && u > .7f)
                    c = Rgb::hex(0x4a3b34);
                if (portrait) {
                    c = mix(Rgb::hex(0x1b2431), Rgb::hex(0x577278), bell(u - .37f, v - .41f, .51f, .58f));
                    c = c + Rgb{.19f, .095f, .035f} * bell(u - .82f, v - .63f, .32f, .29f);
                }
                colour[size_t(y) * W + x] = c;
            }
        if (kept) {
            colour = room;
        } else {
            room = colour;
            roomW = W;
        }
        // Rounded parts: a ray straight into the picture meets an ellipsoid, on the head or on the body.
        auto ellipsoid = [&](const face::Pose &on, Point c, Point r, auto &&keep) {
            auto back = on.turn.back();
            Point ray = back * Point{0, 0, 1};
            auto m = on.at(c);
            float reach = std::max({r.x, r.y, r.z}) * on.scale;
            Point d{ray.x / r.x, ray.y / r.y, ray.z / r.z};
            float aa = d.dot(d);
            for (int y = std::max(0, int(m.y - reach)); y < std::min(int(H), int(m.y + reach) + 1); ++y)
                for (int x = std::max(0, int(m.x - reach)); x < std::min(int(W), int(m.x + reach) + 1); ++x) {
                    auto o = back * (Point{float(x) + .5f - on.origin.x, on.origin.y - float(y) - .5f, 0} * (1 / on.scale));
                    Point p{(o.x - c.x) / r.x, (o.y - c.y) / r.y, (o.z - c.z) / r.z};
                    float b = p.dot(d), k = b * b - aa * (p.dot(p) - 1);
                    if (k < 0)
                        continue;
                    float t = (-b + std::sqrt(k)) / aa, z = t * on.scale + on.origin.z;
                    auto &old = depth[size_t(y) * W + x];
                    if (z <= old)
                        continue;
                    auto hit = o + ray * t;
                    Point n{(hit.x - c.x) / (r.x * r.x), (hit.y - c.y) / (r.y * r.y), (hit.z - c.z) / (r.z * r.z)};
                    n = on.turn * (n * (1 / n.length()));
                    Rgb out;
                    if (keep(hit, n, out)) {
                        old = z;
                        colour[size_t(y) * W + x] = out;
                    }
                }
        };
        auto body = place;
        body.turn = {};
        auto skull = Rgb::hex(skin);
        auto plain = [&](Rgb c, float gloss) {
            return [&, c, gloss](Point, Point n, Rgb &out) {
                out = shade(c, n, gloss);
                return true;
            };
        };
        if (portrait) {
            ellipsoid(body, {0, -11, -3.6f}, {3.95f, 10, 5.6f}, [&](Point p, Point n, Rgb &out) {
                out = shade(skull * (.57f + .29f * step(-8, -12, p.y)), n, .03f);
                return true;
            });
            ellipsoid(body, {0, -18.4f, -6}, {15.5f, 7, 8}, plain(Rgb::hex(shirt), 0));
            ellipsoid(body, {0, -13.6f, -2.8f}, {4.55f, 3.4f, 5.6f}, plain(Rgb::hex(shirt), .02f));
        } else {
            ellipsoid(body, {0, -22.f, -7}, {20, 8.5f, 8}, plain(Rgb::hex(shirt), 0));
            ellipsoid(body, {0, -11, -6}, {5.1f, 10, 4.6f}, plain(skull * .80f, .05f));
        }
        ellipsoid(place, {0, .6f, -4.6f}, {7.6f, 9.2f, 7.8f}, plain(skull, .1f));
        for (float s : {-1.f, 1.f})
            ellipsoid(place, {s * 8.0f, .4f, -4}, {.95f, 2.9f, 1.9f}, plain(skull * .93f, .1f));
        if (portrait) {
            // A swept fringe and a short bob, with locks catching the studio light.
            auto locks = [&](Point p, Point n, Rgb &out) {
                if (p.y < -10.8f + .16f * std::sin(p.x * 2))
                    return false;
                float arc = .54f * p.x + .15f * p.z + .013f * (p.y - 3) * (p.y - 3) * (p.x > 2 ? 1 : -1);
                float strand = .6f * std::sin(arc * 5.2f) + .4f * std::sin(arc * 19 + .3f * p.z);
                float shine = bell(n.y - .63f, n.x + .23f, .23f, .56f);
                out = shade(Rgb::hex(hair) * (1 + .13f * strand), n, .065f) +
                      Rgb{.16f,.12f,.12f} * (shine * (.76f + .24f * strand));
                return true;
            };
            ellipsoid(place, {0, -.45f, -8.8f}, {9.85f, 13.35f, 8.98f}, locks);
            for (float side : {-1.f, 1.f}) {
                ellipsoid(place, {side * 7.63f, .5f, -.95f}, {2.02f, 8.63f, 3.6f}, locks);
                ellipsoid(place, {side * 8.16f, -.2f, -2.f}, {1.64f, 7.95f, 3.35f}, locks);
            }
            ellipsoid(place, {0, 4, -2.6f}, {9.8f, 9.25f, 10.2f}, [&](Point p, Point n, Rgb &out) {
                float arc = p.x - 2.05f + .33f * (p.y - 9);
                float edge = 8.1f - .45f * std::abs(arc) + .25f * std::sin(arc * 1.05f) - .75f * std::max(0.f, std::abs(p.x) - 5.45f);
                if (p.y < edge || p.y < 2.8f - std::abs(p.x) * .26f)
                    return false;
                return locks(p, n, out);
            });
        } else {
            ellipsoid(place, {0, 3.0f, -3.5f}, {8.7f, 10.0f, 9.9f}, [&](Point p, Point n, Rgb &out) {
                // Down to the ears at the sides, and a parting over the forehead.
                float line = 8.3f - .06f * p.x * p.x + .35f * std::sin(p.x * .9f + .6f);
                if (p.z > -4.2f && p.y < line)
                    return false;
                if (p.y < -4)
                    return false;
                float strand = std::sin(p.x * 3.1f + std::sin(p.z * .5f) * 1.5f) * std::sin(p.x * 7.7f + p.y * .6f);
                out = shade(Rgb::hex(hair) * (1 + .10f * strand), n, .22f + .1f * strand);
                return true;
            });
        }
        for (unsigned t = 0; t < face::mesh_triangles; ++t) {
            auto k = face::mesh_indices + t * 3;
            Point p[3];
            for (int j = 0; j < 3; ++j)
                p[j] = place.at(at[k[j]]);
            float area = (p[1].x - p[0].x) * (p[2].y - p[0].y) - (p[1].y - p[0].y) * (p[2].x - p[0].x);
            // Down is down in a picture, so the front goes the other way round.
            if (area >= -1e-4f)
                continue;
            int x0 = std::max(0, int(std::min({p[0].x, p[1].x, p[2].x}))),
                x1 = std::min(int(W) - 1, int(std::max({p[0].x, p[1].x, p[2].x})) + 1),
                y0 = std::max(0, int(std::min({p[0].y, p[1].y, p[2].y}))),
                y1 = std::min(int(H) - 1, int(std::max({p[0].y, p[1].y, p[2].y})) + 1);
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    float px = float(x) + .5f, py = float(y) + .5f, b[3];
                    for (int j = 0; j < 3; ++j) {
                        auto &u = p[(j + 1) % 3], &v = p[(j + 2) % 3];
                        b[j] = ((u.x - px) * (v.y - py) - (u.y - py) * (v.x - px)) / area;
                    }
                    if (b[0] < 0 || b[1] < 0 || b[2] < 0)
                        continue;
                    float z = b[0] * p[0].z + b[1] * p[1].z + b[2] * p[2].z;
                    auto &old = depth[size_t(y) * W + x];
                    if (z <= old)
                        continue;
                    old = z;
                    Point skinAt, n;
                    for (int j = 0; j < 3; ++j) {
                        skinAt = skinAt + canonical(k[j]) * b[j];
                        n = n + normal[k[j]] * b[j];
                    }
                    n = place.turn * (n * (1 / n.length()));
                    float gloss;
                    auto c = paint(skinAt, gloss);
                    auto out = shade(c, n, gloss);
                    // The hair throws a soft shadow on the forehead.
                    if (portrait)
                        out = out * (1 - .22f * step(6.f, 8.5f, skinAt.y + .56f * std::abs(skinAt.x - 2)));
                    else
                        out = out * (1 - .35f * step(5.6f, 7.4f, skinAt.y + .05f * skinAt.x * skinAt.x));
                    colour[size_t(y) * W + x] = out;
                }
        }
        auto dots = [&](Point c, float r, float squash, Rgb out, float hole) {
            auto m = place.at(c);
            float R = r * place.scale;
            for (int y = std::max(0, int(m.y - R)); y < std::min(int(H), int(m.y + R) + 1); ++y)
                for (int x = std::max(0, int(m.x - R)); x < std::min(int(W), int(m.x + R) + 1); ++x) {
                    auto q = place.turn.back() * Point{float(x) - m.x, m.y - float(y), 0} * (1 / place.scale);
                    float d = std::hypot(q.x, q.y / squash) / r;
                    if (d < 1 && d > hole)
                        colour[size_t(y) * W + x] = out;
                }
        };
        if (glasses)
            for (float s : {-1.f, 1.f})
                dots({s * 3.3f, 2.5f, 6}, 2.75f, .86f, Rgb{.09f, .08f, .10f}, .86f);
        if (hand)
            // Four fingers and a palm over the lower half of the face.
            for (int i = 0; i < 5; ++i)
                ellipsoid(body, i ? Point{-5.2f + 1.9f * float(i), -3.6f + .3f * float(i % 3), 11} : Point{2, -9, 10.5f},
                          i ? Point{.95f, 4.6f, 1} : Point{5, 4, 1.4f}, plain(skull * .92f, .1f));
        // Down to the asked size, then what a camera adds: a soft lens, little light and grain.
        std::vector<Rgb> lesser(size_t(w) * h);
        for (unsigned y = 0; y < H; ++y)
            for (unsigned x = 0; x < W; ++x) {
                auto &out = lesser[size_t(y / fine) * w + x / fine];
                out = out + colour[size_t(y) * W + x] * (1.f / float(fine * fine));
            }
        for (int pass = 0; pass < (blur ? 2 : 0); ++pass) {
            auto from = lesser;
            int reach = blur, dx = pass ? 0 : 1, dy = pass ? 1 : 0;
            for (int y = 0; y < int(h); ++y)
                for (int x = 0; x < int(w); ++x) {
                    Rgb sum;
                    for (int d = -reach; d <= reach; ++d)
                        sum = sum + from[size_t(std::clamp(y + d * dy, 0, int(h) - 1)) * w +
                                         size_t(std::clamp(x + d * dx, 0, int(w) - 1))];
                    lesser[size_t(y) * w + x] = sum * (1.f / float(2 * reach + 1));
                }
        }
        std::vector<uint32_t> out(lesser.size());
        for (size_t i = 0; i < out.size(); ++i) {
            auto c = lesser[i] * light;
            float g = noise ? (grain(unsigned(i % w), unsigned(i / w), seed) + grain(unsigned(i % w), unsigned(i / w), seed + 77) - 1) * noise : 0;
            auto byte = [&](float v) { return unsigned(std::clamp(v + g, 0.f, 1.f) * 255 + .5f); };
            out[i] = 0xff000000u | byte(c.r) | byte(c.g) << 8 | byte(c.b) << 16;
        }
        return out;
    }
};

// A film of heads, drawn a few at a time on several threads.
class Film
{
    std::vector<std::vector<uint32_t>> ready;
    std::vector<Head> heads;
    unsigned w, h, first = 0;

  public:
    Film(std::vector<Head> all, unsigned width, unsigned height) : heads(std::move(all)), w(width), h(height) {}
    const std::vector<uint32_t> &at(unsigned i)
    {
        if (ready.empty() || i < first || i >= first + ready.size()) {
            first = i;
            ready.assign(std::min<size_t>(16, heads.size() - i), {});
            std::vector<std::thread> threads;
            for (unsigned t = 0; t < 4; ++t)
                threads.emplace_back([&, t] {
                    for (size_t k = t; k < ready.size(); k += 4)
                        ready[k] = heads[first + k].pixels(w, h);
                });
            for (auto &t : threads)
                t.join();
        }
        return ready[i - first];
    }
};
} // namespace fixture
