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
            Point a, b;
            float from, to;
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
                if (closed || i + 1 < n)
                    edges.push_back({p, line[(i + 1) % n], float(i) / float(n - 1), float(i + 1) / float(n - 1)});
            }
        int px0 = std::clamp(int((x0 - left) / per), 0, w), px1 = std::clamp(int((x1 - left) / per) + 1, 0, w),
            py0 = std::clamp(int((top - y1) / per), 0, h), py1 = std::clamp(int((top - y0) / per) + 1, 0, h);
        soft = std::max(soft, per * 1.5f);
        for (int y = py0; y < py1; ++y)
            for (int x = px0; x < px1; ++x) {
                float cx = left + (float(x) + .5f) * per, cy = top - (float(y) + .5f) * per, best = 1e9f, along = 0;
                bool in = false;
                for (auto &[a, b, from, to] : edges) {
                    float dx = b.x - a.x, dy = b.y - a.y, len = dx * dx + dy * dy;
                    float t = len > 0 ? std::clamp(((cx - a.x) * dx + (cy - a.y) * dy) / len, 0.f, 1.f) : 0;
                    float ex = cx - a.x - dx * t, ey = cy - a.y - dy * t, d = ex * ex + ey * ey;
                    if (d < best) {
                        best = d;
                        along = from + (to - from) * t;
                    }
                    if ((a.y > cy) != (b.y > cy) && cx < (a.x - b.x) * (cy - b.y) / (a.y - b.y) + b.x)
                        in = !in;
                }
                best = std::sqrt(best);
                float half = width / 2 * (taper ? std::sqrt(std::max(0.f, 1 - (2 * along - 1) * (2 * along - 1))) : 1);
                float inside = width > 0 ? half - best : in ? best : -best;
                float a = std::clamp(inside / soft + .5f, 0.f, 1.f);
                a = a * a * (3 - 2 * a) * strength;
                if (a <= 0)
                    continue;
                // Over what is there, weighed by how much it covers.
                auto p = rgba.data() + (size_t(y) * w + size_t(x)) * 4;
                float old = float(p[3]) / 255, sum = a + old * (1 - a);
                for (int c = 0; c < 3; ++c)
                    p[c] = uint8_t((float(rgb >> (8 * c) & 255) * a + float(p[c]) * old * (1 - a)) / sum + .5f);
                p[3] = uint8_t(sum * 255 + .5f);
            }
    }

    void without(const Canvas &cut)
    {
        for (size_t i = 3; i < rgba.size(); i += 4)
            rgba[i] = uint8_t(rgba[i] * (255 - cut.rgba[i]) / 255);
    }

    // Clear places keep the colour beside them, so that a smooth edge doesn't pick up black.
    void bleed()
    {
        for (int pass = 0; pass < 4; ++pass)
            for (int dir : {1, -1})
                for (int i = 0; i < w * h; ++i) {
                    int k = dir > 0 ? i : w * h - 1 - i, x = k % w, y = k / w;
                    auto p = rgba.data() + size_t(k) * 4;
                    if (p[3] || p[0] || p[1] || p[2])
                        continue;
                    for (int from : {x ? k - 1 : k, x + 1 < w ? k + 1 : k, y ? k - w : k, y + 1 < h ? k + w : k}) {
                        auto q = rgba.data() + size_t(from) * 4;
                        if (q[3] || q[0] || q[1] || q[2]) {
                            std::copy_n(q, 3, p);
                            break;
                        }
                    }
                }
    }
};
} // namespace face
