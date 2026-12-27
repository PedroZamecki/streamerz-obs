// SPDX-License-Identifier: GPL-2.0-or-later
// A mannequin with no face of its own, to show and write looks on (scripts/dummy_model.py says where it is from).
// Each point a tracker would find on it is known exactly, for any turn, size and expression.
#pragma once
#include "art.h"
#include "tracking.h"
#include <cstring>

namespace drawn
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
inline float bell(float x, float y, float rx, float ry)
{
    return std::exp(-(x * x / (rx * rx) + y * y / (ry * ry)));
}

// Where a head is and what it does.
struct Posed {
    // Radians: yaw to the right of the picture, pitch up, roll clockwise. The middle of the face as fractions of the
    // picture, and pixels in a centimetre for a picture 720 high.
    float yaw = 0, pitch = 0, roll = 0, cx = .5f, cy = .5f, scale = 17;
    // Expressions from 0 to 1.
    float open = 0, smile = 0, brows = 0, left = 0, right = 0, kiss = 0;

    static Point canonical(unsigned i) { return face::canonical(i); }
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
    // The points of the eyes, that the mesh doesn't have.
    static Point eye(unsigned i)
    {
        float t = 1.5707963f * float((i - 468) % 5 - 1), r = (i - 468) % 5 ? .58f : 0;
        auto c = iris(i < 473 ? -1.f : 1.f);
        return {c.x + r * std::cos(t), c.y + r * std::sin(t), c.z};
    }
    std::array<float, face::Count> scores() const { return {open, brows, smile, std::min(left, right), left - right, right - left, kiss}; }
};

class Dummy : public Posed
{
    struct Corner {
        Point at, normal;
        float head, light; // how much it goes with the head, and how much light reaches it
    };
    struct Model {
        std::vector<Corner> corners;
        std::vector<uint16_t> indices;
        size_t shell; // the corners of triangles before the joints
        std::array<Point, face::points> fit; // where the points of a face are on it
        Model()
        {
            auto from = face::dummy_model;
            auto take = [&](auto &to) {
                std::memcpy(&to, from, sizeof to);
                from += sizeof to;
            };
            uint16_t sizes[4];
            take(sizes);
            shell = sizes[2] * 3u;
            for (unsigned i = 0; i < sizes[0]; ++i) {
                int16_t p[3];
                int8_t n[3];
                uint8_t more[2];
                take(p), take(n), take(more);
                corners.push_back({Point{float(p[0]), float(p[1]), float(p[2])} * (1.f / 512),
                                   Point{float(n[0]), float(n[1]), float(n[2])} * (1.f / 127), float(more[0]) / 255, float(more[1]) / 255});
            }
            indices.resize(sizes[1] * 3u);
            std::memcpy(indices.data(), from, indices.size() * 2);
            for (unsigned i = 0; i < face::points; ++i)
                fit[i] = lay(i < face::mesh_points ? canonical(i) : eye(i));
        }
        // From the middle of the head through a point, to the surface.
        Point lay(Point to) const
        {
            const Point from{0, 0, -4};
            auto way = to - from;
            float reach = 0;
            for (size_t i = 0; i < shell; i += 3) {
                auto &a = corners[indices[i]];
                if (a.head < .5f)
                    continue;
                auto u = corners[indices[i + 1]].at - a.at, v = corners[indices[i + 2]].at - a.at, s = from - a.at;
                auto p = way.cross(v), q = s.cross(u);
                float area = u.dot(p);
                if (std::abs(area) < 1e-6f)
                    continue;
                float x = s.dot(p) / area, y = way.dot(q) / area, t = v.dot(q) / area;
                if (x >= 0 && y >= 0 && x + y <= 1)
                    reach = std::max(reach, t);
            }
            return reach > 0 ? from + way * (reach + .08f / way.length()) : to;
        }
    };
    // How much of a place on the shell an eye, a brow or the mouth covers.
    float mark(Point p) const
    {
        auto oval = [](float x, float y, float rx, float ry) { return (std::hypot(x / rx, y / ry) - 1) * std::min(rx, ry); };
        auto &eye = model().fit[p.x < 0 ? 468 : 473], &lip = model().fit[13];
        float x = p.x - eye.x, y = p.y - eye.y, shut = p.x < 0 ? right : left;
        float gap = oval(x, y + .12f * shut * x * x, .85f, 1.15f - 1.02f * shut);
        if (brows > 0)
            gap = std::min(gap, oval(x, y - 1.6f - .5f * brows + .1f * x * x, 1.2f, .16f));
        float wide = (1.7f + .5f * smile) * (1 - .68f * kiss);
        gap = std::min(gap, oval(p.x, p.y - lip.y + .55f * open + (.3f - .16f * p.x * p.x) * smile, wide, .15f + .95f * open + .4f * kiss));
        return step(.06f, -.06f, gap);
    }
    static const Model &model()
    {
        static const Model made;
        return made;
    }

  public:
    bool marks = false; // two eyes and a mouth, for looks that change or wait for them
    face::Face truth(unsigned w, unsigned h) const
    {
        face::Face f;
        f.serial = 1;
        auto p = pose(w, h);
        auto &fit = model().fit;
        for (unsigned i = 0; i < face::points; ++i)
            f.at[i] = p.at(i < face::mesh_points ? fit[i] + moved(i) - canonical(i) : fit[i]);
        f.scores = scores();
        return f;
    }

    // Red, green, blue and full alpha, a byte each. `cover` gets how much of each point is the mannequin.
    std::vector<uint32_t> pixels(unsigned w, unsigned h, std::vector<float> *cover = nullptr) const
    {
        constexpr unsigned fine = 2; // samples each way, for a smooth edge
        const unsigned W = w * fine, H = h * fine;
        std::vector<Rgb> colour(size_t(W) * H);
        std::vector<float> depth(colour.size(), -1e9f);
        for (unsigned y = 0; y < H; ++y)
            for (unsigned x = 0; x < W; ++x) {
                float u = float(x) / float(W), v = float(y) / float(H);
                colour[size_t(y) * W + x] = mix(Rgb::hex(0x1b2431), Rgb::hex(0x577278), bell(u - .37f, v - .41f, .51f, .58f)) +
                                            Rgb{.19f, .095f, .035f} * bell(u - .82f, v - .63f, .32f, .29f);
            }
        auto unit = [](Point p) { return p * (1 / std::max(p.length(), 1e-6f)); };
        const Point lamp = unit({-.55f, .55f, .75f}), half = unit(lamp + Point{0, 0, 1}), back = unit({.9f, .35f, -.25f});
        auto lit = [&](bool shell, Point n, float light, Point on) {
            auto c = shell ? Rgb::hex(0xc4c9d3) : Rgb::hex(0x343945);
            if (marks && shell && on.z > -2)
                c = mix(c, Rgb::hex(0x232834), mark(on));
            float wrap = std::max(0.f, (n.dot(lamp) + .35f) / 1.35f), edge = 1 - std::clamp(n.z, 0.f, 1.f);
            float shine = std::pow(std::max(0.f, n.dot(half)), 30.f) * (shell ? .24f : .14f);
            float rim = std::max(0.f, n.dot(back) + .15f) * edge * edge;
            light = light * light;
            return c * (Rgb{.30f, .33f, .39f} * (light * (.8f + .2f * n.y)) + Rgb{.78f, .75f, .71f} * (wrap * (.35f + .65f * light))) +
                   Rgb{1, .98f, .95f} * shine + Rgb{.62f, .44f, .30f} * (rim * light);
        };
        auto head = pose(W, H), body = head;
        body.turn = {};
        auto &m = model();
        std::vector<Point> at(m.corners.size()), normal(at.size());
        for (size_t i = 0; i < at.size(); ++i) {
            auto &c = m.corners[i];
            at[i] = body.at(c.at) * (1 - c.head) + head.at(c.at) * c.head;
            normal[i] = c.normal * (1 - c.head) + head.turn * c.normal * c.head;
        }
        for (size_t t = 0; t < m.indices.size(); t += 3) {
            auto k = &m.indices[t];
            const Point p[] = {at[k[0]], at[k[1]], at[k[2]]};
            float area = (p[1].x - p[0].x) * (p[2].y - p[0].y) - (p[1].y - p[0].y) * (p[2].x - p[0].x);
            // Down is down in a picture, so the front goes the other way round.
            if (area >= -1e-4f)
                continue;
            int x0 = std::max(0, int(std::min({p[0].x, p[1].x, p[2].x}))), x1 = std::min(int(W) - 1, int(std::max({p[0].x, p[1].x, p[2].x})) + 1),
                y0 = std::max(0, int(std::min({p[0].y, p[1].y, p[2].y}))), y1 = std::min(int(H) - 1, int(std::max({p[0].y, p[1].y, p[2].y})) + 1);
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    float px = float(x) + .5f, py = float(y) + .5f, b[3], z = 0, light = 0;
                    for (int j = 0; j < 3; ++j) {
                        auto &u = p[(j + 1) % 3], &v = p[(j + 2) % 3];
                        b[j] = ((u.x - px) * (v.y - py) - (u.y - py) * (v.x - px)) / area;
                        z += b[j] * p[j].z;
                    }
                    auto &old = depth[size_t(y) * W + x];
                    if (b[0] < 0 || b[1] < 0 || b[2] < 0 || z <= old)
                        continue;
                    old = z;
                    Point n, on;
                    for (int j = 0; j < 3; ++j) {
                        n = n + normal[k[j]] * b[j];
                        on = on + m.corners[k[j]].at * b[j];
                        light += m.corners[k[j]].light * b[j];
                    }
                    colour[size_t(y) * W + x] = lit(t < m.shell, unit(n), light, on);
                }
        }
        std::vector<uint32_t> out(size_t(w) * h);
        if (cover)
            cover->assign(out.size(), 0);
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x) {
                Rgb c;
                for (unsigned i = 0; i < fine * fine; ++i) {
                    auto from = size_t(y * fine + i / fine) * W + x * fine + i % fine;
                    c = c + colour[from] * (1.f / (fine * fine));
                    if (cover && depth[from] > -1e8f)
                        (*cover)[size_t(y) * w + x] += 1.f / (fine * fine);
                }
                auto byte = [](float v) { return unsigned(std::clamp(v, 0.f, 1.f) * 255 + .5f); };
                out[size_t(y) * w + x] = 0xff000000u | byte(c.r) | byte(c.g) << 8 | byte(c.b) << 16;
            }
        return out;
    }
};
} // namespace drawn
