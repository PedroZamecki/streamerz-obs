// SPDX-License-Identifier: GPL-2.0-or-later
// Paint for the skin. It is drawn once, on the face rolled flat, and the graphics card lays it on the moving skin.
#pragma once
#include "shapes.h"

namespace face
{
// The skin rolled off a cylinder: close to centimetres in front, and out to 12 at the ears.
inline Point flat(Point p)
{
    return {std::atan2(p.x, p.z + 7) * 11.5f, p.y, 0};
}

struct Canvas {
    static constexpr float left = -12.4f, top = 8.8f, wide = 24.8f, high = 18.6f; // centimetres
    int w = 1024, h = 768;
    float per = wide / 1024; // centimetres in a pixel
    Canvas() = default;
    // What has no sharp edges needs a quarter of the points.
    explicit Canvas(int fine) : w(256 * fine), h(192 * fine), per(wide / float(256 * fine)) {}
    std::vector<uint8_t> rgba;
    static Point place(Point p) { return {(p.x - left) / wide, (top - p.y) / high, 0}; }

    // Filled outlines (one inside another makes a hole), or a line of some width, thinner to its ends when `taper`.
    void draw(const std::vector<std::vector<Point>> &lines, bool closed, float width, bool taper, float soft, uint32_t rgb,
              float strength)
    {
        if (rgba.empty())
            rgba.assign(size_t(w) * h * 4, 0);
        struct Edge {
            float ax, ay, bx, by, dx, dy, invLen, invSlope, from, dfrom, minX, maxX, minY, maxY;
        };
        std::vector<Edge> edges;
        float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f, reach = width + soft + .1f;
        for (auto &line : lines)
            for (size_t i = 0, n = line.size(); i < n; ++i) {
                auto p = line[i];
                x0 = std::min(x0, p.x - reach);
                x1 = std::max(x1, p.x + reach);
                y0 = std::min(y0, p.y - reach);
                y1 = std::max(y1, p.y + reach);
                if (closed || i + 1 < n) {
                    auto q = line[(i + 1) % n];
                    float dx = q.x - p.x, dy = q.y - p.y, len = dx * dx + dy * dy;
                    float from = float(i) / float(n - 1);
                    edges.push_back({p.x, p.y, q.x, q.y, dx, dy, len > 0 ? 1.f / len : 0.f,
                                     p.y != q.y ? (p.x - q.x) / (p.y - q.y) : 0.f, from, float(i + 1) / float(n - 1) - from,
                                     std::min(p.x, q.x), std::max(p.x, q.x), std::min(p.y, q.y), std::max(p.y, q.y)});
                }
            }
        std::sort(edges.begin(), edges.end(), [](const Edge &a, const Edge &b) { return a.minX < b.minX; });
        int px0 = std::clamp(int((x0 - left) / per), 0, w), px1 = std::clamp(int((x1 - left) / per) + 1, 0, w),
            py0 = std::clamp(int((top - y1) / per), 0, h), py1 = std::clamp(int((top - y0) / per) + 1, 0, h);
        soft = std::max(soft, per * 1.5f);
        const float maxDist = (width > 0 ? width * .5f : 0.f) + soft * .5f + 1e-5f, maxDist2 = maxDist * maxDist,
                    invSoft = 1.f / soft;
        const uint8_t cr = uint8_t(rgb & 255), cg = uint8_t(rgb >> 8 & 255), cb = uint8_t(rgb >> 16 & 255);
        const float fr = float(cr), fg = float(cg), fb = float(cb);
        struct Active {
            const Edge *e;
            float dy2;
        };
        std::vector<Active> rowEdges;
        std::vector<float> crossings;
        rowEdges.reserve(edges.size());
        crossings.reserve(edges.size());
        for (int y = py0; y < py1; ++y) {
            float cy = top - (float(y) + .5f) * per;
            rowEdges.clear();
            crossings.clear();
            for (auto &e : edges) {
                if (width <= 0 && ((e.ay > cy) != (e.by > cy)))
                    crossings.push_back(e.bx + (cy - e.by) * e.invSlope);
                float dyBox = cy < e.minY ? e.minY - cy : (cy > e.maxY ? cy - e.maxY : 0.f);
                if (float dy2 = dyBox * dyBox; dy2 < maxDist2)
                    rowEdges.push_back({&e, dy2});
            }
            if (rowEdges.empty() && crossings.empty())
                continue;
            if (width <= 0)
                std::sort(crossings.begin(), crossings.end());
            size_t ci = 0;
            auto row = rgba.data() + size_t(y) * w * 4;
            for (int x = px0; x < px1; ++x) {
                float cx = left + (float(x) + .5f) * per;
                bool in = false;
                if (width <= 0) {
                    while (ci < crossings.size() && !(cx < crossings[ci]))
                        ++ci;
                    in = ((crossings.size() - ci) & 1) != 0;
                }
                float best = maxDist2, along = 0;
                for (auto &[ep, dy2] : rowEdges) {
                    if (ep->minX - maxDist > cx)
                        break;
                    if (cx > ep->maxX + maxDist || dy2 >= best)
                        continue;
                    float dxBox = cx < ep->minX ? ep->minX - cx : (cx > ep->maxX ? cx - ep->maxX : 0.f);
                    if (dxBox * dxBox + dy2 >= best)
                        continue;
                    float t = ep->invLen > 0 ? std::clamp(((cx - ep->ax) * ep->dx + (cy - ep->ay) * ep->dy) * ep->invLen, 0.f, 1.f) : 0.f;
                    float ex = cx - ep->ax - ep->dx * t, ey = cy - ep->ay - ep->dy * t, d = ex * ex + ey * ey;
                    if (d < best) {
                        best = d;
                        along = ep->from + ep->dfrom * t;
                    }
                }
                float a;
                if (best >= maxDist2) {
                    if (width > 0 || !in)
                        continue;
                    a = strength;
                } else {
                    float dist = std::sqrt(best);
                    float half = width * .5f * (taper ? std::sqrt(std::max(0.f, 1.f - (2.f * along - 1.f) * (2.f * along - 1.f))) : 1.f);
                    float inside = width > 0 ? half - dist : in ? dist : -dist;
                    a = std::clamp(inside * invSoft + .5f, 0.f, 1.f);
                    a = a * a * (3.f - 2.f * a) * strength;
                    if (a <= 0)
                        continue;
                }
                // Over what is there, weighed by how much it covers.
                auto p = row + size_t(x) * 4;
                if (!p[3]) {
                    p[0] = cr;
                    p[1] = cg;
                    p[2] = cb;
                    p[3] = uint8_t(a * 255.f + .5f);
                } else {
                    float old = float(p[3]) * (1.f / 255.f), keep = old * (1.f - a), inv = 1.f / (a + keep);
                    p[0] = uint8_t((fr * a + float(p[0]) * keep) * inv + .5f);
                    p[1] = uint8_t((fg * a + float(p[1]) * keep) * inv + .5f);
                    p[2] = uint8_t((fb * a + float(p[2]) * keep) * inv + .5f);
                    p[3] = uint8_t((a + keep) * 255.f + .5f);
                }
            }
        }
    }

    void without(const Canvas &cut)
    {
        for (size_t i = 3; i < rgba.size(); i += 4)
            if (uint8_t c = cut.rgba[i])
                rgba[i] = uint8_t(rgba[i] * (255 - c) / 255);
    }

    // Clear places keep the colour beside them, so that a smooth edge doesn't pick up black.
    void bleed()
    {
        auto filled = [](const uint8_t *p) { return (p[0] | p[1] | p[2] | p[3]) != 0; };
        for (int pass = 0; pass < 4; ++pass) {
            bool changed = false;
            for (int y = 0; y < h; ++y) {
                auto row = rgba.data() + size_t(y) * w * 4;
                for (int x = 0; x < w; ++x) {
                    auto p = row + size_t(x) * 4;
                    if (filled(p))
                        continue;
                    const uint8_t *q = nullptr;
                    if (x && filled(p - 4))
                        q = p - 4;
                    else if (x + 1 < w && filled(p + 4))
                        q = p + 4;
                    else if (y && filled(p - size_t(w) * 4))
                        q = p - size_t(w) * 4;
                    else if (y + 1 < h && filled(p + size_t(w) * 4))
                        q = p + size_t(w) * 4;
                    if (q) {
                        std::copy_n(q, 3, p);
                        changed = true;
                    }
                }
            }
            for (int y = h - 1; y >= 0; --y) {
                auto row = rgba.data() + size_t(y) * w * 4;
                for (int x = w - 1; x >= 0; --x) {
                    auto p = row + size_t(x) * 4;
                    if (filled(p))
                        continue;
                    const uint8_t *q = nullptr;
                    if (x && filled(p - 4))
                        q = p - 4;
                    else if (x + 1 < w && filled(p + 4))
                        q = p + 4;
                    else if (y && filled(p - size_t(w) * 4))
                        q = p - size_t(w) * 4;
                    else if (y + 1 < h && filled(p + size_t(w) * 4))
                        q = p + size_t(w) * 4;
                    if (q) {
                        std::copy_n(q, 3, p);
                        changed = true;
                    }
                }
            }
            if (!changed)
                break;
        }
    }
};
} // namespace face
