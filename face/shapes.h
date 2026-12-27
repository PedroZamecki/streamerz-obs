// SPDX-License-Identifier: GPL-2.0-or-later
// Solid shapes made from a few numbers, in centimetres on the canonical head: right, up, to the camera.
#pragma once
#include "tracking.h"

namespace face
{
struct Vertex {
    Point at, normal;
    uint32_t color = 0xffffffff; // red in the lowest byte
    float shine = 0, metal = 0, glow = 0, sway = 0;
};
struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
};

// A soft line through the points, `n` steps between two of them.
inline std::vector<Point> curve(const std::vector<Point> &p, bool closed, int n)
{
    if (p.size() < 3 || n < 2)
        return p;
    std::vector<Point> out;
    int count = int(p.size()), spans = closed ? count : count - 1;
    auto at = [&](int i) { return closed ? p[size_t((i % count + count) % count)] : p[size_t(std::clamp(i, 0, count - 1))]; };
    for (int i = 0; i < spans; ++i)
        for (int k = 0; k < n; ++k) {
            // Centripetal Catmull-Rom: no loops where points are close.
            auto a = at(i - 1), b = at(i), c = at(i + 1), d = at(i + 2);
            auto gap = [](Point x, Point y) { return std::max(std::sqrt((y - x).length()), 1e-3f); };
            float t0 = 0, t1 = t0 + gap(a, b), t2 = t1 + gap(b, c), t3 = t2 + gap(c, d), t = t1 + (t2 - t1) * float(k) / float(n);
            auto blend = [&](Point x, Point y, float u, float v) { return x * ((v - t) / (v - u)) + y * ((t - u) / (v - u)); };
            auto e = blend(a, b, t0, t1), f = blend(b, c, t1, t2), g = blend(c, d, t2, t3);
            out.push_back(blend(blend(e, f, t0, t2), blend(f, g, t1, t3), t1, t2));
        }
    if (!closed)
        out.push_back(p.back());
    return out;
}

// Rows of points, sewn into a surface. `around` joins the end of a row to its start.
inline void sew(Mesh &m, const std::vector<std::vector<Point>> &rows, bool around)
{
    auto base = uint32_t(m.vertices.size()), n = uint32_t(rows[0].size());
    for (auto &row : rows)
        for (auto p : row)
            m.vertices.push_back({p, {}});
    for (uint32_t r = 0; r + 1 < rows.size(); ++r)
        for (uint32_t i = 0; i < (around ? n : n - 1); ++i) {
            uint32_t a = base + r * n + i, b = base + r * n + (i + 1) % n, c = a + n, d = b + n;
            for (auto k : {a, b, c, b, d, c})
                m.indices.push_back(k);
        }
}

// A line (distance from the middle, height) turned around the upright axis.
inline void lathe(Mesh &m, const std::vector<Point> &line, int slices)
{
    std::vector<std::vector<Point>> rows;
    for (auto p : line) {
        std::vector<Point> row;
        for (int i = 0; i < slices; ++i) {
            float t = 6.2831853f * float(i) / float(slices);
            row.push_back({p.x * std::sin(t), p.y, p.x * std::cos(t)});
        }
        rows.push_back(row);
    }
    sew(m, rows, true);
}

inline void ball(Mesh &m, Point r, int slices)
{
    std::vector<std::vector<Point>> rows;
    int stacks = slices / 2;
    for (int j = 0; j <= stacks; ++j) {
        float v = 3.1415927f * float(j) / float(stacks);
        std::vector<Point> row;
        for (int i = 0; i < slices; ++i) {
            float t = 6.2831853f * float(i) / float(slices);
            row.push_back({r.x * std::sin(v) * std::sin(t), -r.y * std::cos(v), r.z * std::sin(v) * std::cos(t)});
        }
        rows.push_back(row);
    }
    sew(m, rows, true);
}

// A round bar along a line. The radius goes from point to point; `flat` presses it in depth.
inline void tube(Mesh &m, const std::vector<Point> &path, const std::vector<float> &radius, bool closed, float flat, int sides)
{
    std::vector<std::vector<Point>> rows;
    size_t n = path.size();
    Point up{0, 0, 1};
    for (size_t i = 0; i < n + (closed ? 1 : 0); ++i) {
        auto k = i % n;
        auto before = path[closed ? (k + n - 1) % n : (k ? k - 1 : 0)], after = path[closed ? (k + 1) % n : std::min(k + 1, n - 1)];
        auto along = after - before;
        along = along * (1 / std::max(along.length(), 1e-5f));
        // Carried along the line, so that the bar doesn't twist.
        up = up - along * up.dot(along);
        if (up.length() < .1f)
            up = std::abs(along.y) < .9f ? Point{0, 1, 0} - along * along.y : Point{1, 0, 0} - along * along.x;
        up = up * (1 / up.length());
        auto side = along.cross(up);
        float at = float(k) / float(closed ? n : std::max<size_t>(n - 1, 1)) * float(radius.size() - (closed ? 0 : 1));
        size_t r = std::min(size_t(at), radius.size() - 1), q = closed ? (r + 1) % radius.size() : std::min(r + 1, radius.size() - 1);
        float size = radius[r] + (radius[q] - radius[r]) * (at - float(r));
        std::vector<Point> row;
        for (int j = 0; j < sides; ++j) {
            float t = 6.2831853f * float(j) / float(sides);
            row.push_back(path[k] + side * (size * std::sin(t)) + up * (size * flat * std::cos(t)));
        }
        if (!closed && !i)
            rows.push_back(std::vector<Point>(size_t(sides), path[0]));
        rows.push_back(row);
        if (!closed && i + 1 == n)
            rows.push_back(std::vector<Point>(size_t(sides), path[k]));
    }
    sew(m, rows, true);
}

// A flat outline given thickness, with round edges and a front and back that swell by `puff`.
inline void plate(Mesh &m, const std::vector<Point> &outline, Point centre, float thick, float puff)
{
    float round = std::min(thick / 2, .35f);
    struct Ring {
        float in, z;
    };
    // From the middle of the front over the edge to the middle of the back.
    std::vector<Ring> rings;
    for (float t : {0.f, .25f, .5f, .7f, .85f, .95f, 1.f})
        rings.push_back({t, thick / 2 + puff * std::sqrt(std::max(0.f, 1 - t * t))});
    for (float a : {.4f, .8f, 1.2f, 1.5708f})
        rings.push_back({1 + std::sin(a) * .001f, thick / 2 - round + round * std::cos(a)});
    auto front = rings;
    for (auto it = front.rbegin(); it != front.rend(); ++it)
        rings.push_back({it->in, -it->z});
    size_t n = outline.size();
    std::vector<Point> out(n);
    for (size_t i = 0; i < n; ++i) {
        auto d = outline[(i + 1) % n] - outline[(i + n - 1) % n];
        float s = std::max(std::hypot(d.x, d.y), 1e-5f);
        out[i] = {d.y / s, -d.x / s, 0};
    }
    float turn = 0;
    for (size_t i = 0; i < n; ++i) {
        auto a = outline[i], b = outline[(i + 1) % n];
        turn += a.x * b.y - a.y * b.x;
    }
    std::vector<std::vector<Point>> rows;
    for (auto r : rings) {
        std::vector<Point> row;
        float edge = r.in > 1 ? (r.in - 1) / .001f * round : 0;
        for (size_t i = 0; i < n; ++i) {
            auto p = centre + (outline[i] - centre) * std::min(r.in, 1.f) + out[i] * (turn > 0 ? edge : -edge);
            p.z = r.z;
            row.push_back(p);
        }
        // Counterclockwise from the front, whichever way it was drawn.
        if (turn < 0)
            std::reverse(row.begin(), row.end());
        rows.push_back(row);
    }
    std::reverse(rows.begin(), rows.end());
    sew(m, rows, true);
}

// Round shading: each point faces as the surfaces around it do. Points in the same place are taken as one.
inline void soften(Mesh &m)
{
    for (size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        auto &a = m.vertices[m.indices[i]], &b = m.vertices[m.indices[i + 1]], &c = m.vertices[m.indices[i + 2]];
        auto n = (b.at - a.at).cross(c.at - a.at);
        for (auto v : {&a, &b, &c})
            v->normal = v->normal + n;
    }
    std::vector<size_t> order(m.vertices.size());
    for (size_t i = 0; i < order.size(); ++i)
        order[i] = i;
    auto key = [&](size_t i) {
        auto p = m.vertices[i].at;
        auto q = [](float v) { return std::lround(v * 500); };
        return std::array<long, 3>{q(p.x), q(p.y), q(p.z)};
    };
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return key(a) < key(b); });
    for (size_t i = 0; i < order.size();) {
        size_t j = i;
        Point sum;
        for (; j < order.size() && key(order[j]) == key(order[i]); ++j)
            sum = sum + m.vertices[order[j]].normal;
        sum = sum * (1 / std::max(sum.length(), 1e-9f));
        for (; i < j; ++i)
            m.vertices[order[i]].normal = sum;
    }
}
} // namespace face
