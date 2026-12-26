// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "gallery.h"
#include "tracking.h"
#include <obs-module.h>
#include <sstream>
#include <vector>

namespace face
{
struct Layer {
    std::string id, shape;
    unsigned point, rgba;
    float x, y, rx, ry, degrees, depth;
    unsigned trigger = 0;
};

inline std::vector<Layer> parse(const std::string &text)
{
    std::istringstream input(text);
    input.imbue(std::locale::classic());
    std::vector<Layer> result;
    std::string line;
    while (std::getline(input, line)) {
        if (line.empty() || line.front() == '#')
            continue;
        Layer item{};
        std::string trigger, extra;
        std::istringstream row(line);
        row.imbue(std::locale::classic());
        if (!(row >> item.id >> item.shape >> item.point >> std::hex >> item.rgba >> std::dec >> item.x >> item.y >>
              item.rx >> item.ry >> item.degrees >> item.depth >> trigger) ||
            row >> extra || item.point >= 478 || result.size() >= 256 || item.rx <= 0 || item.ry <= 0 || item.rx > 4 ||
            item.ry > 4 || std::abs(item.x) > 4 || std::abs(item.y) > 4 || std::abs(item.degrees) > 360 ||
            std::abs(item.depth) > 1 ||
            (item.shape != "disk" && item.shape != "tip" && item.shape != "ring" && item.shape != "star" &&
             item.shape != "heart" && item.shape != "lips" && item.shape != "fade" && item.shape != "warp"))
            return {};
        for (unsigned i = 0; i < Count; ++i)
            if (trigger == names[i])
                item.trigger = 1u << i;
        if (!item.trigger && trigger != "-")
            return {};
        result.push_back(item);
    }
    return result;
}

struct Options {
    std::vector<Layer> layers;
    float size = 1, x = 0, y = 0, angle = 0, opacity = 1;
    uint32_t tint = 0xffffff;
    unsigned faces = 1;
    bool warp = false;
};

// OBS's immediate buffer fits 512 vertices. Keep whole triangles together.
class Batch
{
    gs_effect_t *effect;
    bool textured;
    int count = 0;
    void flush()
    {
        if (count)
            gs_render_stop(GS_TRIS);
        count = 0;
    }

  public:
    Batch(gs_texture_t *image)
        : effect(obs_get_base_effect(image ? OBS_EFFECT_DEFAULT : OBS_EFFECT_SOLID)), textured(image != nullptr)
    {
        if (image)
            gs_effect_set_texture(gs_effect_get_param_by_name(effect, "image"), image);
        else {
            vec4 white;
            vec4_set(&white, 1, 1, 1, 1);
            gs_effect_set_vec4(gs_effect_get_param_by_name(effect, "color"), &white);
        }
        gs_effect_loop(effect, textured ? "Draw" : "SolidColored");
    }
    ~Batch()
    {
        flush();
        gs_effect_loop(effect, textured ? "Draw" : "SolidColored");
    }
    void vertex(Point p, uint32_t color, Point uv = {})
    {
        if (count == 480)
            flush();
        if (!count++)
            gs_render_start(false);
        if (textured)
            gs_texcoord(uv.x, uv.y, 0);
        else
            gs_color(color);
        gs_vertex2f(p.x, p.y);
    }
};

// The frame's axes follow the eyes. Depth is measured from the plane of the
// temples, positive towards the camera. A far-side anchor can turn out of view.
struct Draw {
    const Motion &m;
    uint64_t now;
    float w, h;
    Point point(unsigned i) const
    {
        auto p = m.at(i, now);
        return {p.x * w, p.y * h, p.z * w};
    }

    void layer(Batch &batch, const Layer &l, const Options &o) const
    {
        if (l.trigger && !(m.smooth.active & l.trigger))
            return;
        auto left = point(33), right = point(263), axis = right - left;
        float span = axis.length();
        if (span < 2)
            return;
        float yaw = std::clamp(axis.z / span, -.95f, .95f);
        auto anchor = point(l.point);
        float scale = o.size * span;
        float roll = std::atan2(axis.y, axis.x) + o.angle * .017453293f;
        Point u{std::cos(roll), std::sin(roll)}, v{-u.y, u.x};
        float squeeze = std::sqrt(1 - yaw * yaw);
        auto centre = anchor + u * (scale * ((l.x + o.x) * squeeze - yaw * l.depth)) + v * (scale * (l.y + o.y));
        float angle = l.degrees * .017453293f;
        auto a = (u * std::cos(angle) + v * std::sin(angle)) * (scale * l.rx * squeeze);
        auto b = (v * std::cos(angle) - u * std::sin(angle)) * (scale * l.ry);
        auto alpha = unsigned((l.rgba & 255) * o.opacity);
        auto channel = [&](unsigned shift) {
            return ((l.rgba >> (shift + 8)) & 255) * ((o.tint >> shift) & 255) / 255;
        };
        uint32_t color = (alpha << 24) | (channel(0) << 16) | (channel(8) << 8) | channel(16);
        if (l.shape == "lips") {
            constexpr unsigned outer[] = {61, 40, 37, 0, 267, 270, 291, 321, 314, 17, 84, 91, 61};
            constexpr unsigned inner[] = {78, 80, 82, 13, 312, 310, 308, 318, 317, 14, 87, 88, 78};
            for (int j = 0; j < 12; ++j)
                for (auto k : {outer[j], outer[j + 1], inner[j], inner[j], outer[j + 1], inner[j + 1]})
                    batch.vertex(point(k), color);
            return;
        }
        if (l.shape == "warp") {
            // Limit the displacement to an ellipse inscribed in the detected
            // face. Moving the control outside the head cannot warp the room.
            auto eyes = (left + right) * .5f;
            auto p = centre - eyes;
            float nx = (p.x * axis.x + p.y * axis.y) / (span * span * squeeze * squeeze * .665f);
            float ny = ((p.y * axis.x - p.x * axis.y) / (span * span * squeeze) - .08f) / .81f;
            float room = 1 - std::sqrt(nx * nx + ny * ny);
            if (room <= 0)
                return;
            float fit = std::min(1.f, room * .665f * span * squeeze / std::max(a.length(), b.length()));
            a = a * fit;
            b = b * fit;
            // The outer ring is fixed. Intermediate UV rings stretch or compress
            // the interior without sampling across the outline.
            constexpr int slices = 24, rings = 5;
            for (int i = 0; i < slices; ++i) {
                auto ray = [&](int k) {
                    float t = 6.2831853f * k / slices;
                    return a * std::cos(t) + b * std::sin(t);
                };
                auto first = ray(i), second = ray(i + 1);
                auto vertex = [&](Point r, int ring) {
                    float d = float(ring) / rings;
                    auto dest = centre + r * d;
                    auto src = centre + r * (d * (1 - l.depth * o.opacity * (1 - d) * (1 + d)));
                    batch.vertex(dest, 0, {src.x / w, src.y / h});
                };
                for (int j = 0; j < rings; ++j) {
                    vertex(first, j);
                    vertex(first, j + 1);
                    vertex(second, j + 1);
                    if (j) {
                        vertex(first, j);
                        vertex(second, j + 1);
                        vertex(second, j);
                    }
                }
            }
            return;
        }
        if (anchor.z + span * (yaw * l.x - l.depth) > (left.z + right.z) * .5f + .44f * span)
            return;
        int n = l.shape == "tip" ? 3 : l.shape == "star" ? 8 : 40;
        auto edge = [&](int i) {
            float t = 6.2831853f * i / n;
            float x = std::sin(t), y = -std::cos(t);
            if (l.shape == "tip")
                return centre + a * (i == 1 ? 1.f : i == 2 ? -1.f : 0.f) + b * (i % 3 ? 1.f : -1.f);
            if (l.shape == "heart")
                return centre + a * (x * x * x) +
                       b * ((13 * y + 5 * std::cos(2 * t) + 2 * std::cos(3 * t) + std::cos(4 * t)) / 17);
            return centre + (a * x + b * y) * ((l.shape == "star" && i % 2) ? .28f : 1.f);
        };
        if (l.shape == "tip" && l.depth < 0) {
            // Clip the back of ears and crowns against the local forehead
            // tangent on the same side. It follows the head even when rolled.
            auto top = point(10), side = point(l.x < 0 ? 103 : 332);
            auto side_of = [&](Point p) {
                float cross = (side.x - top.x) * (p.y - top.y) - (side.y - top.y) * (p.x - top.x);
                return l.x < 0 ? -cross : cross;
            };
            std::array<Point, 4> clipped{};
            unsigned count = 0;
            for (int i = 0; i < 3; ++i) {
                auto p = edge(i), q = edge(i + 1);
                float d = side_of(p), e = side_of(q);
                if (d <= 0)
                    clipped[count++] = p;
                if ((d <= 0) != (e <= 0))
                    clipped[count++] = p + (q - p) * (d / (d - e));
            }
            for (unsigned i = 2; i < count; ++i)
                for (auto k : {0u, i - 1, i})
                    batch.vertex(clipped[k], color);
            return;
        }
        auto prev = edge(0);
        for (int i = 1; i <= n; ++i) {
            auto next = edge(i);
            if (l.shape == "ring") {
                auto p = prev + (centre - prev) * .14f, q = next + (centre - next) * .14f;
                for (auto pt : {prev, next, q, prev, q, p})
                    batch.vertex(pt, color);
            } else {
                uint32_t rim = l.shape == "fade" ? color & 0xffffff : color;
                batch.vertex(centre, color);
                batch.vertex(prev, rim);
                batch.vertex(next, rim);
            }
            prev = next;
        }
    }
};
} // namespace face
