// SPDX-License-Identifier: GPL-2.0-or-later
// Draws the looks on the faces. Everything here runs on OBS's graphics thread.
#pragma once
#include "effect.h"
#include "look.h"
#include <map>
#include <obs-module.h>

namespace face
{
using Weak = std::shared_ptr<obs_weak_source_t>;

// One look a person put on, with their changes. `key` tells it from the others.
inline void sprite(gs_texture_t *texture, unsigned w, unsigned h)
{
    auto effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
    gs_effect_set_texture(gs_effect_get_param_by_name(effect, "image"), texture);
    while (gs_effect_loop(effect, "Draw"))
        gs_draw_sprite(texture, 0, w, h);
}
// Draws on a texture of its own, empty at first.
template <typename Draw> gs_texture_t *render(gs_texrender_t *&buffer, unsigned w, unsigned h, Draw &&draw)
{
    if (!buffer)
        buffer = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
    if (!buffer)
        return nullptr;
    gs_texrender_reset(buffer);
    if (!gs_texrender_begin_with_color_space(buffer, w, h, GS_CS_SRGB))
        return nullptr;
    vec4 blank{};
    gs_clear(GS_CLEAR_COLOR, &blank, 0, 0);
    gs_ortho(0, float(w), 0, float(h), -100, 100);
    gs_blend_state_push();
    gs_blend_function(GS_BLEND_ONE, GS_BLEND_ZERO);
    draw();
    gs_blend_state_pop();
    gs_texrender_end(buffer);
    return gs_texrender_get_texture(buffer);
}

struct Layer {
    std::string key;
    std::shared_ptr<const Look> look;
    Options options;
    Weak picture;                      // an image source of OBS, laid on the anchor
    std::shared_ptr<obs_source_t> own; // that source, when it was made for a file
    std::string asked;                 // as it was asked for, to tell it back
    uint64_t started = 0;
    float elapsed = 0, speed = 1;
    uint64_t end = 0;    // when it goes by itself, or 0
    uint64_t left = 0;   // since when it is on its way out, or 0
};

struct Buffer {
    gs_vertbuffer_t *vertices = nullptr;
    gs_indexbuffer_t *indices = nullptr;
    void clear()
    {
        gs_vertexbuffer_destroy(vertices);
        gs_indexbuffer_destroy(indices);
        vertices = nullptr;
        indices = nullptr;
    }
    // Points, a colour and four numbers each; normals too for solid shapes.
    bool create(size_t count, const uint32_t *index, size_t indexCount, bool normals, bool dynamic, const Vertex *from = nullptr)
    {
        auto data = gs_vbdata_create();
        data->num = count;
        data->points = static_cast<vec3 *>(bzalloc(count * sizeof(vec3)));
        data->colors = static_cast<uint32_t *>(bzalloc(count * sizeof(uint32_t)));
        if (normals)
            data->normals = static_cast<vec3 *>(bzalloc(count * sizeof(vec3)));
        data->num_tex = 1;
        data->tvarray = static_cast<gs_tvertarray *>(bzalloc(sizeof(gs_tvertarray)));
        data->tvarray[0].width = 4;
        data->tvarray[0].array = bzalloc(count * sizeof(vec4));
        if (from)
            for (size_t i = 0; i < count; ++i) {
                auto &v = from[i];
                vec3_set(data->points + i, v.at.x, v.at.y, v.at.z);
                vec3_set(data->normals + i, v.normal.x, v.normal.y, v.normal.z);
                data->colors[i] = v.color;
                vec4_set(static_cast<vec4 *>(data->tvarray[0].array) + i, v.shine, v.metal, v.glow, v.sway);
            }
        vertices = gs_vertexbuffer_create(data, dynamic ? GS_DYNAMIC : 0);
        if (vertices && index) {
            auto copy = static_cast<uint32_t *>(bmalloc(indexCount * sizeof(uint32_t)));
            std::copy_n(index, indexCount, copy);
            indices = gs_indexbuffer_create(GS_UNSIGNED_LONG, copy, indexCount, 0);
        }
        return vertices && (!index || indices);
    }
    struct Writer {
        vec3 *points;
        uint32_t *colors;
        vec4 *uv;
        void set(size_t i, Point p, uint32_t color, float a, float b, float c, float d) const
        {
            vec3_set(points + i, p.x, p.y, p.z);
            colors[i] = color;
            vec4_set(uv + i, a, b, c, d);
        }
    };
    Writer writer() const
    {
        auto data = gs_vertexbuffer_get_data(vertices);
        return {data->points, data->colors, static_cast<vec4 *>(data->tvarray[0].array)};
    }
    void set(size_t i, Point p, uint32_t color, float a, float b, float c, float d) const
    {
        writer().set(i, p, color, a, b, c, d);
    }
    void draw(size_t count = 0) const
    {
        gs_load_vertexbuffer(vertices);
        gs_load_indexbuffer(indices);
        gs_draw(GS_TRIS, 0, uint32_t(count));
    }
};

// A value that eases towards 0 or 1.
struct Fade {
    float value = 0;
    void step(bool on, float dt, float seconds) { value = std::clamp(value + (on ? dt : -dt) / seconds, 0.f, 1.f); }
    float soft() const { return value * value * (3 - 2 * value); }
    // Overshoots a little, as something that pops up.
    float pop() const
    {
        float t = value - 1;
        return 1 + t * t * (2.7f * t + 1.7f);
    }
};

struct Particle {
    Point at, speed;
    float age = 0, life = 1, size = 1, angle = 0, spin = 0;
    uint32_t color = 0;
    Kind kind = Heart;
    uint64_t shot = 0;
};

// One face on the screen, as drawn: it fades in and out by itself, and things on it sway behind its movement.
struct Shown {
    Pose pose;
    std::array<Point, points> on{};
    unsigned serial = 0, active = 0;
    Fade here;
    Point last, swing, speed;
    float width = 1;
};

class Scene
{
    static constexpr unsigned grid = 40, sparks = 220, strip = 30;
    // One for all, made at the first use and kept until OBS closes: each time OBS makes shaders again, some memory
    // never comes back (3.7 MB for these, with OBS 33 and Mesa 26).
    static inline gs_effect_t *effect = nullptr;
    bool made_ = false;
    Buffer mesh, hidden, square, bent, spark, ribbon, billboard;
    gs_texrender_t *solids = nullptr;
    unsigned solidW = 0, solidH = 0;
    gs_texture_t *nothing = nullptr;
    struct Made {
        std::shared_ptr<const Look> look;
        Buffer solid, clear;
        std::array<gs_texture_t *, 3> paint{};
        std::array<Fade, limit> when;
        std::array<std::vector<Fade>, limit> bends, magic;
        std::array<std::vector<float>, limit> due;
        gs_texrender_t *picture = nullptr;
        gs_texture_t *sheet = nullptr;
        bool used = false;
        void clearAll()
        {
            solid.clear();
            clear.clear();
            for (auto &t : paint)
                gs_texture_destroy(t);
            gs_texrender_destroy(picture);
            gs_texture_destroy(sheet);
        }
    };
    std::map<std::string, Made> made;
    std::vector<Particle> particles;
    unsigned random = 1;
    float w = 0, h = 0, time = 0, dt = 0;

    float chance()
    {
        random = random * 1664525u + 1013904223u;
        return float(random >> 8) / 16777216;
    }
    // libobs forgets every value at the end of a technique, so they are kept here and given to each.
    enum Param : unsigned {
        P_image, P_tint, P_cover, P_room, P_turn0, P_turn1, P_turn2, P_rotation, P_anchor, P_place, P_swing, P_texel,
        P_redRow, P_greenRow, P_blueRow, P_waveRow, P_gainRow, P_tone, P_dye, P_behind, P_light, P_strength, P_time,
        P_edge, P_size, P_count
    };
    static constexpr const char *paramNames[P_count] = {
        "image", "tint", "cover", "room", "turn0", "turn1", "turn2", "rotation", "anchor", "place", "swing", "texel",
        "redRow", "greenRow", "blueRow", "waveRow", "gainRow", "tone", "dye", "behind", "light", "strength", "time",
        "edge", "size"};
    struct Value {
        std::array<float, 4> number{};
        unsigned count = 0;
        gs_texture_t *texture = nullptr;
    };
    std::array<gs_eparam_t *, P_count> params{};
    std::array<Value, P_count> values{};
    uint32_t activeParams = 0;
    void keep(Param p, Value v)
    {
        values[p] = v;
        activeParams |= 1u << p;
    }
    void set(Param p, float v) { keep(p, {{v}, 1}); }
    void set(Param p, float x, float y, float z, float w4) { keep(p, {{x, y, z, w4}, 4}); }
    void sized(float x, float y) { keep(P_size, {{x, y}, 2}); }
    void set(Param p, gs_texture_t *t) { keep(p, {{}, 0, t}); }
    // All of the current target.
    void whole(const char *technique, unsigned tw, unsigned th)
    {
        sized(float(tw), float(th));
        auto out = square.writer();
        for (unsigned k = 0; k < 4; ++k) {
            float u = float(k & 1), v = float(k >> 1);
            out.set(k, {u * float(tw), v * float(th), 0}, 0xffffffff, u, v, 0, 0);
        }
        gs_vertexbuffer_flush(square.vertices);
        with(technique, [&] { square.draw(6); });
    }
    template <typename Draw> void with(const char *technique, Draw &&draw)
    {
        for (uint32_t mask = activeParams; mask; mask &= mask - 1) {
            unsigned i = 0;
            uint32_t bit = mask & (~mask + 1);
            while (bit >>= 1)
                ++i;
            auto &value = values[i];
            if (value.count)
                gs_effect_set_val(params[i], value.number.data(), value.count * sizeof(float));
            else
                gs_effect_set_texture(params[i], value.texture ? value.texture : nothing);
        }
        while (gs_effect_loop(effect, technique))
            draw();
    }

    // The canonical face and a skull behind it: what is drawn only to hide things that go behind the head.
    bool prepare()
    {
        if (made_)
            return true;
        char *error = nullptr;
        if (!effect)
            effect = gs_effect_create(drawing, "streamerz-face.effect", &error);
        if (!effect) {
            blog(LOG_ERROR, "Streamerz face filters can't draw here: %s", error ? error : "no reason given");
            bfree(error);
            return false;
        }
        for (unsigned i = 0; i < P_count; ++i)
            params[i] = gs_effect_get_param_by_name(effect, paramNames[i]);
        std::vector<uint32_t> index(mesh_indices, mesh_indices + mesh_triangles * 3);
        bool ok = mesh.create(mesh_points, index.data(), index.size(), false, true);
        Mesh skull;
        ball(skull, {7.3f, 9.4f, 8.2f}, 28);
        for (auto &v : skull.vertices)
            v.at = v.at + Point{0, 1.7f, -4.4f};
        // The points of the face come first and are moved to fit this one.
        std::vector<Vertex> all(mesh_points);
        for (auto &i : skull.indices)
            index.push_back(i + mesh_points);
        all.insert(all.end(), skull.vertices.begin(), skull.vertices.end());
        ok = ok && hidden.create(all.size(), index.data(), index.size(), true, true, all.data());
        std::vector<uint32_t> cells;
        for (uint32_t y = 0; y < grid; ++y)
            for (uint32_t x = 0; x < grid; ++x) {
                uint32_t a = y * (grid + 1) + x;
                for (auto k : {a, a + 1, a + grid + 1, a + 1, a + grid + 2, a + grid + 1})
                    cells.push_back(k);
            }
        ok = ok && bent.create((grid + 1) * (grid + 1), cells.data(), cells.size(), false, true);
        cells.clear();
        for (uint32_t i = 0; i < sparks; ++i)
            for (uint32_t k : {0, 1, 2, 1, 3, 2})
                cells.push_back(i * 4 + k);
        ok = ok && spark.create(sparks * 4, cells.data(), cells.size(), false, true) &&
             square.create(4 * (limit + 1), cells.data(), 6 * (limit + 1), false, true) &&
             billboard.create(4, cells.data(), 6, true, true, std::vector<Vertex>(4).data());
        cells.clear();
        for (uint32_t i = 0; i < strip; ++i)
            for (uint32_t k : {0, 1, 2, 1, 3, 2})
                cells.push_back(i * 2 + k);
        ok = ok && ribbon.create((strip + 1) * 2, cells.data(), cells.size(), false, true);
        const uint8_t clear[4]{};
        auto from = clear;
        nothing = gs_texture_create(1, 1, GS_RGBA, 1, &from, 0);
        return made_ = ok && nothing;
    }

    // From a place in the drawn picture to the place in the camera's that is shown there.
    struct Bending {
        struct One {
            Point at;
            float a, b, c, d, rx, ry, shrink, mx, my;
        };
        std::vector<One> all;
        Point from(Point p) const
        {
            for (auto it = all.rbegin(); it != all.rend(); ++it) {
                auto &o = *it;
                float x = p.x - o.at.x, y = p.y - o.at.y, det = o.a * o.d - o.b * o.c;
                float u = (o.d * x - o.b * y) / det, v = (o.a * y - o.c * x) / det;
                float r = u * u / (o.rx * o.rx) + v * v / (o.ry * o.ry);
                if (r >= 1)
                    continue;
                float f = (1 - r) * (1 - r);
                u = u * (1 - f * o.shrink) - f * o.mx;
                v = v * (1 - f * o.shrink) - f * o.my;
                p = {o.at.x + o.a * u + o.b * v, o.at.y + o.c * u + o.d * v, p.z};
            }
            return p;
        }
        Point to(Point p) const
        {
            auto q = p;
            for (int i = 0; i < 6 && !all.empty(); ++i) {
                auto f = from(q);
                q.x += p.x - f.x;
                q.y += p.y - f.y;
            }
            return q;
        }
    };

    Point live(const Shown &f, const Anchor &a) const
    {
        return a.mean([&](unsigned i) { return f.on[i]; });
    }

    Bending bending(const Shown &f, unsigned face, const std::vector<Layer> &layers, const std::vector<Made *> &active)
    {
        Bending out;
        // From the side there is nothing left to press flat.
        float front = std::clamp(((f.pose.turn * Point{0, 0, 1}).z - .25f) / .35f, 0.f, 1.f);
        for (size_t li = 0; li < layers.size(); ++li) {
            auto *mp = active[li];
            if (!mp || mp->look->bends.empty())
                continue;
            auto &l = layers[li];
            auto &m = *mp;
            for (size_t i = 0; i < m.look->bends.size(); ++i) {
                auto &b = m.look->bends[i];
                float k = l.options.opacity * f.here.soft() * m.when[face].soft() * front * m.bends[face][i].soft();
                if (l.look->duration) {
                    float age = l.elapsed - l.look->impact;
                    k *= age < 0 ? 0.f : std::max(0.f, 1.f - age * 2.6f);
                }
                if (k <= 0)
                    continue;
                auto at = f.pose.at(live(f, b.at));
                auto x = f.pose.turn * Point{1, 0, 0} * f.pose.scale, y = f.pose.turn * Point{0, 1, 0} * f.pose.scale;
                float size = 1 + (b.size - 1) * k;
                out.all.push_back({at, x.x, y.x, -x.y, -y.y, b.rx * l.options.size, b.ry * l.options.size, 1 - 1 / size, b.mx * k, b.my * k});
            }
        }
        return out;
    }

    void head(const Shown &f, const Layer *l, const Look *look, float size)
    {
        auto &p = f.pose;
        Point x = p.turn.back() * Point{1, 0, 0} * p.scale, y = p.turn.back() * Point{0, 1, 0} * p.scale,
              z = p.turn.back() * Point{0, 0, 1} * p.scale;
        set(P_turn0, x.x, x.y, x.z, p.origin.x);
        set(P_turn1, y.x, y.y, y.z, p.origin.y);
        set(P_turn2, z.x, z.y, z.z, 0);
        Point still, at;
        float angle = 0;
        if (look) {
            still = look->on.still();
            at = live(f, look->on);
        }
        if (l) {
            at = at + Point{l->options.x, l->options.y, 0} * 8.9f;
            angle = -l->options.angle * .017453293f;
            size *= l->options.size;
        }
        if (look && look->fit)
            size *= f.width;
        Turn rotation;
        if (look && look->animation.duration > 0) {
            auto &a = look->animation;
            float t = look->duration && l ? l->elapsed : std::fmod(time, a.duration);
            if (!a.translation.keys.empty())
                at = at + a.translation.at(t).value * size;
            if (!a.scale.keys.empty())
                size *= a.scale.at(t).value.x;
            if (!a.rotation.keys.empty()) {
                auto k = a.rotation.at(t, true);
                rotation = {k.w, k.value.x, k.value.y, k.value.z};
            }
        }
        set(P_rotation, rotation.x, rotation.y, rotation.z, rotation.w);
        set(P_anchor, still.x, still.y, still.z, size);
        set(P_place, at.x, at.y, at.z, angle);
        auto s = p.turn.back() * f.swing;
        set(P_swing, s.x, s.y, s.z, p.scale);
    }

    static const std::array<Point, mesh_points> &uvs()
    {
        static const auto all = [] {
            std::array<Point, mesh_points> out{};
            for (unsigned i = 0; i < mesh_points; ++i)
                out[i] = Canvas::place(flat(canonical(i)));
            return out;
        }();
        return all;
    }

    void paints(const Shown &f, unsigned face, const Bending &bends, gs_texture_t *image, const std::vector<Layer> &layers,
                const std::vector<Made *> &active)
    {
        bool any = false;
        for (auto *mp : active)
            if (mp)
                for (auto t : mp->paint)
                    any |= t != nullptr;
        if (!any)
            return;
        auto basis = f.pose.basis();
        auto rz = f.pose.turn.back() * Point{0, 0, 1};
        auto &nrm = normals();
        auto &edge = rim();
        auto &uv = uvs();
        const float invW = 1.f / w, invH = 1.f / h;
        const bool hasBends = !bends.all.empty();
        auto out = mesh.writer();
        for (unsigned i = 0; i < mesh_points; ++i) {
            auto at = basis.at(f.on[i]), seen = hasBends ? bends.to(at) : at;
            float k = std::clamp((rz.dot(nrm[i]) - .06f) / .24f, 0.f, 1.f) * edge[i];
            out.set(i, {seen.x, seen.y, 0}, 0xffffffu | uint32_t(k * 255) << 24, uv[i].x, uv[i].y, at.x * invW, at.y * invH);
        }
        gs_vertexbuffer_flush(mesh.vertices);
        set(P_image, image);
        const float reach = f.pose.scale * .30f;
        set(P_texel, reach * invW, 0, 0, reach * invH);
        for (int kind : {2, 0, 1})
            for (size_t li = 0; li < layers.size(); ++li) {
                auto *mp = active[li];
                if (!mp || !mp->paint[size_t(kind)])
                    continue;
                auto &l = layers[li];
                float k = l.options.opacity * f.here.soft() * mp->when[face].soft();
                if (k <= 0)
                    continue;
                set(P_strength, k);
                set(kind == 1 ? P_cover : P_tint, mp->paint[size_t(kind)]);
                if (kind == 0)
                    gs_blend_function_separate(GS_BLEND_DSTCOLOR, GS_BLEND_ZERO, GS_BLEND_ZERO, GS_BLEND_ONE);
                with(kind == 2 ? "Soften" : kind == 0 ? "Tint" : "Cover", [&] { mesh.draw(); });
                gs_blend_function_separate(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA, GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
            }
    }

    // Solid shapes are drawn aside, larger than they are shown for smooth edges, with a depth of their own.
    bool solid(const std::array<Shown, limit> &faces, const std::vector<Layer> &layers, const std::vector<Made *> &active,
               float &x0, float &y0, float &x1, float &y1, unsigned &tw, unsigned &th)
    {
        x0 = y0 = 1e9f;
        x1 = y1 = -1e9f;
        for (unsigned i = 0; i < limit; ++i) {
            auto &f = faces[i];
            if (f.here.value <= 0)
                continue;
            for (size_t li = 0; li < layers.size(); ++li) {
                auto *mp = active[li];
                if (!mp || mp->when[i].value <= 0)
                    continue;
                auto &l = layers[li];
                float reach = l.picture ? 9 : mp->look->reach;
                if (reach <= 0)
                    continue;
                auto at = f.pose.at(live(f, mp->look->on) + Point{l.options.x, l.options.y, 0} * 8.9f);
                reach = (reach * l.options.size * 1.25f + 1.f) * f.pose.scale;
                x0 = std::min(x0, at.x - reach);
                x1 = std::max(x1, at.x + reach);
                y0 = std::min(y0, at.y - reach);
                y1 = std::max(y1, at.y + reach);
            }
        }
        x0 = std::max(0.f, std::floor(x0));
        y0 = std::max(0.f, std::floor(y0));
        x1 = std::min(w, std::ceil(x1));
        y1 = std::min(h, std::ceil(y1));
        if (x1 <= x0 || y1 <= y0)
            return false;
        float more = std::min(2.f, std::sqrt(1.6e6f / ((x1 - x0) * (y1 - y0))));
        auto room = [](float v) { return (unsigned(v) + 255) / 256 * 256; };
        unsigned needW = room((x1 - x0) * more), needH = room((y1 - y0) * more);
        if (needW > solidW || needH > solidH || needW * needH * 3 < solidW * solidH) {
            solidW = needW;
            solidH = needH;
        }
        // The spare room shows more of the picture around, so that nothing has to be cut to a part of it.
        x1 = x0 + float(solidW) / more;
        y1 = y0 + float(solidH) / more;
        tw = solidW;
        th = solidH;
        if (!solids)
            solids = gs_texrender_create(GS_RGBA, GS_Z24_S8);
        gs_texrender_reset(solids);
        if (!solids || !gs_texrender_begin_with_color_space(solids, tw, th, GS_CS_SRGB))
            return false;
        vec4 blank{};
        gs_clear(GS_CLEAR_COLOR | GS_CLEAR_DEPTH, &blank, 1, 0);
        gs_ortho(x0, x1, y0, y1, -100, 100);
        gs_blend_state_push();
        gs_enable_blending(true);
        gs_blend_function_separate(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA, GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
        gs_enable_depth_test(true);
        gs_depth_function(GS_LEQUAL);
        for (unsigned i = 0; i < limit; ++i) {
            auto &f = faces[i];
            if (f.here.value <= 0)
                continue;
            auto out = hidden.writer();
            for (unsigned k = 0; k < mesh_points; ++k) {
                // A little inside, so that what lies on the skin shows.
                auto p = f.on[k];
                p.z -= .35f;
                out.set(k, p, 0, 0, 0, 0, 0);
            }
            gs_vertexbuffer_flush(hidden.vertices);
            head(f, nullptr, nullptr, 1);
            set(P_strength, 0.f);
            gs_enable_color(false, false, false, false);
            with("Solid", [&] { hidden.draw(); });
            gs_enable_color(true, true, true, true);
            for (bool clear : {false, true})
                for (size_t li = 0; li < layers.size(); ++li) {
                    auto *mp = active[li];
                    if (!mp)
                        continue;
                    auto &l = layers[li];
                    auto &m = *mp;
                    auto &buffer = clear ? m.clear : m.solid;
                    float k = l.options.opacity * f.here.soft() * std::min(1.f, m.when[i].value * 3);
                    if (k <= 0)
                        continue;
                    if (!buffer.vertices && !(clear && (m.picture || m.sheet)))
                        continue;
                    head(f, &l, m.look.get(), .55f + .45f * m.when[i].pop() * f.here.pop());
                    set(P_strength, k);
                    if (buffer.vertices)
                        with("Solid", [&] { buffer.draw(); });
                    if (clear && (m.picture || m.sheet))
                        photo(m, l);
                }
        }
        gs_enable_depth_test(false);
        gs_blend_state_pop();
        gs_texrender_end(solids);
        return true;
    }

    void photo(Made &m, const Layer &l)
    {
        auto texture = m.sheet ? m.sheet : gs_texrender_get_texture(m.picture);
        if (!texture)
            return;
        auto count = m.look->frames;
        auto frame = unsigned(time * m.look->fps) % count;
        float a = float(gs_texture_get_width(texture)) / count, b = float(gs_texture_get_height(texture)), most = std::max(a, b);
        auto still = m.look->on.still();
        auto out = billboard.writer();
        for (unsigned i = 0; i < 4; ++i) {
            float x = float(i & 1), y = float(i >> 1);
            out.set(i, still + Point{(x - .5f) * 8.9f * a / most, (.5f - y) * 8.9f * b / most, 1.2f}, 0xffffffff, (frame + x) / count, y, 0, 0);
        }
        gs_vertexbuffer_flush(billboard.vertices);
        set(P_tint, texture);
        auto c = l.options.dye < 0 ? 0xffffffu : unsigned(l.options.dye);
        set(P_dye, float(c & 255) / 255, float(c >> 8 & 255) / 255, float(c >> 16 & 255) / 255, 1);
        with("Picture", [&] { billboard.draw(); });
    }

    bool load(Made &m, const Weak &weak)
    {
        auto source = obs_weak_source_get_source(weak.get());
        if (!source)
            return false;
        unsigned sw = obs_source_get_width(source), sh = obs_source_get_height(source);
        bool ok = false;
        if (sw && sh) {
            if (!m.picture)
                m.picture = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
            float shrink = std::min(1.f, 1024.f / float(std::max(sw, sh)));
            gs_texrender_reset(m.picture);
            if (gs_texrender_begin_with_color_space(m.picture, std::max(1u, unsigned(float(sw) * shrink)), std::max(1u, unsigned(float(sh) * shrink)), GS_CS_SRGB)) {
                vec4 blank{};
                gs_clear(GS_CLEAR_COLOR, &blank, 0, 0);
                gs_ortho(0, float(sw), 0, float(sh), -100, 100);
                gs_blend_state_push();
                gs_blend_function(GS_BLEND_ONE, GS_BLEND_ZERO);
                obs_source_video_render(source);
                gs_blend_state_pop();
                gs_texrender_end(m.picture);
                ok = true;
            }
        }
        obs_source_release(source);
        return ok;
    }

    void release(Made &m, unsigned i, const Shown &f, const Layer &l)
    {
        if (l.look->duration && (l.elapsed < l.look->impact || l.elapsed > l.look->impact + .35f))
            return;
        for (size_t k = 0; k < m.look->magic.size(); ++k) {
            auto &g = m.look->magic[k];
            if (g.what >= Rainbow || m.magic[i][k].value <= 0 || !m.when[i].value || !f.serial)
                continue;
            for (m.due[i][k] += dt * g.rate; m.due[i][k] >= 1 && particles.size() < sparks; m.due[i][k] -= 1) {
                auto from = g.mirror && chance() < .5f ? g.from.mirrored() : g.from;
                bool other = live(f, from).x < 0;
                Particle p;
                float s = f.pose.scale * l.options.size, angle = 1.5707963f - (other ? -g.angle : g.angle) + (chance() - .5f) * g.spread * 2;
                p.at = f.pose.at(live(f, from) + Point{l.options.x, l.options.y, 0} * 8.9f);
                p.at.x += (chance() - .5f) * s * g.area;
                p.at.y += (chance() - .5f) * s * g.area * .5f;
                p.speed = Point{std::cos(angle), -std::sin(angle), 0} * (g.speed * s * (.7f + .6f * chance())) + f.speed * .25f;
                p.speed.z = g.fall * s;
                p.life = g.life * (.75f + .5f * chance());
                p.size = g.size * s * (.6f + .7f * chance()) / 2;
                p.angle = (chance() - .5f) * (g.what == Tear() || g.what == Kisses ? .4f : .9f);
                p.spin = (chance() - .5f) * 2.4f;
                p.color = g.colors[std::min(size_t(chance() * float(g.colors.size())), g.colors.size() - 1)];
                p.kind = g.what;
                p.shot = l.started;
                particles.push_back(p);
            }
            m.due[i][k] = std::min(m.due[i][k], 1.f);
        }
    }
    static constexpr Kind Tear() { return Drop; }

    // Lets go of what flies, and moves it on.
    void fly(const std::array<Shown, limit> &faces, const std::vector<Layer> &layers)
    {
        for (unsigned i = 0; i < limit; ++i)
            for (auto &l : layers)
                if (auto it = made.find(l.key); it != made.end() && faces[i].here.value > 0)
                    release(it->second, i, faces[i], l);
        for (auto &p : particles) {
            if (p.shot && std::none_of(layers.begin(), layers.end(), [&](auto &l) { return l.started == p.shot; }))
                p.age = p.life;
            p.age += dt;
            p.speed.y += p.speed.z * dt;
            p.speed.x *= 1 - std::min(1.f, .5f * dt);
            p.at.x += p.speed.x * dt;
            p.at.y += p.speed.y * dt;
            if (p.kind != Drop)
                p.at.x += std::sin(p.age * 3 + p.angle * 9) * p.size * dt * .6f;
            p.angle += p.kind == Drop ? 0 : p.spin * dt;
        }
        particles.erase(std::remove_if(particles.begin(), particles.end(), [](auto &p) { return p.age >= p.life; }), particles.end());
    }

    void effects(const std::array<Shown, limit> &faces, const std::vector<Layer> &layers)
    {
        for (unsigned i = 0; i < limit; ++i)
            for (auto &l : layers) {
                auto it = made.find(l.key);
                if (it == made.end() || faces[i].here.value <= 0)
                    continue;
                auto &m = it->second;
                for (size_t k = 0; k < m.look->magic.size(); ++k)
                    if (m.look->magic[k].what >= Rainbow)
                        stream(faces[i], m.look->magic[k], m.magic[i][k].value * m.when[i].value, l);
            }
        fly(faces, layers);
        // Orbit the head in its own coordinate system. These stars live for one draw.
        auto before = particles.size();
        for (auto &l : layers) {
            float age = l.elapsed - l.look->impact;
            if (!l.look->stars || age < 0 || l.left)
                continue;
            for (auto &f : faces)
                if (f.here.value > 0)
                    for (int j = 0; j < 5 && particles.size() < sparks; ++j) {
                        float angle = age * 5 + j * 1.256637f;
                        Particle p;
                        p.kind = Star;
                        p.at = f.pose.at({9 * std::cos(angle), 10 + 1.8f * std::sin(angle), 6 * std::sin(angle)});
                        p.age = .25f;
                        p.size = f.pose.scale * (1.4f + .44f * std::sin(angle)) * f.here.value * l.options.size *
                                 std::clamp((l.look->duration - l.elapsed) * 4, 0.f, 1.f);
                        p.angle = age * 4 + j;
                        p.color = j % 2 ? 0x53dcff : 0x2baaff;
                        particles.push_back(p);
                    }
        }
        size_t n = 0;
        if (!particles.empty()) {
            auto out = spark.writer();
            for (auto &p : particles) {
                float t = p.age / p.life, in = std::min(1.f, p.age * 7), outA = std::clamp((1 - t) * 4, 0.f, 1.f);
                float size = p.size * (p.kind == Spark ? std::sin(t * 3.1416f) : in * (2 - in)), c = std::cos(p.angle) * size, s = std::sin(p.angle) * size;
                auto color = p.color | uint32_t(outA * 255) << 24;
                for (unsigned k = 0; k < 4; ++k) {
                    float u = k & 1 ? 1.f : -1.f, v = k & 2 ? -1.f : 1.f;
                    out.set(n * 4 + k, {p.at.x + c * u - s * -v, p.at.y + s * u - c * v, 0}, color, u, v, float(p.kind), p.age + p.spin);
                }
                ++n;
            }
        }
        particles.resize(before);
        if (n) {
            gs_vertexbuffer_flush(spark.vertices);
            with("Shape", [&] { spark.draw(n * 6); });
        }
    }

    // What pours out of the mouth, in a soft arc down and to where the head looks.
    void stream(const Shown &f, const Magic &g, float shown, const Layer &l)
    {
        if (shown <= 0)
            return;
        const bool fire = g.what == Fire;
        auto top = f.pose.at(f.on[13]), low = f.pose.at(f.on[14]), left = f.pose.at(f.on[78]), right = f.pose.at(f.on[308]);
        auto to = f.pose.turn * Point{0, 0, 1};
        float s = f.pose.scale, open = std::hypot(low.x - top.x, low.y - top.y);
        Point side = right - left;
        side = side * (1 / std::max(std::hypot(side.x, side.y), 1e-3f));
        // As wide as the opening is seen, from the side too.
        float from = 1e9f, until = -1e9f;
        for (unsigned i : {13u, 14u, 78u, 81u, 87u, 178u, 308u, 311u, 317u, 402u}) {
            auto p = f.pose.at(f.on[i]) - top;
            float x = p.x * side.x + p.y * side.y;
            from = std::min(from, x);
            until = std::max(until, x);
        }
        float wide = std::max(until - from, s * 1.6f) * .94f;
        Point down{-side.y, side.x, 0}, start = top + side * ((from + until) / 2);
        float long_ = (fire ? 19 : 26) * l.options.size * s;
        auto at = [&](float t) {
            // Over the lower lip first, then out along the head and down by its own weight.
            Point p = start + down * (open * std::min(1.f, t * 9));
            t = std::max(0.f, t - .1f) / .9f;
            float out = fire ? 1.1f : .75f;
            p.x += to.x * long_ * t * out;
            p.y += -to.y * long_ * t * out + long_ * (fire ? .80f * t : .28f * t + .72f * t * t);
            return p;
        };
        auto out = ribbon.writer();
        for (unsigned i = 0; i <= strip; ++i) {
            float t = float(i) / strip;
            auto p = at(t), d = at(t + .02f) - at(std::max(0.f, t - .02f));
            float n = std::max(std::hypot(d.x, d.y), 1e-3f), bend = std::min(1.f, t * 5);
            Point across{d.y / n, -d.x / n, 0};
            across = across * bend + side * (1 - bend);
            float half = wide / 2 * l.options.size * (fire ? 1.05f + 2.9f * t : 1 + 1.15f * t);
            if (!fire)
                half *= 1 + .04f * std::sin(t * 9 - time * 6);
            for (unsigned k = 0; k < 2; ++k) {
                auto q = p + across * (k ? half : -half);
                out.set(i * 2 + k, {q.x, q.y, 0}, 0xffffffff, float(k), t, 0, fire ? .35f + .65f * shown : shown * 1.12f);
            }
        }
        gs_vertexbuffer_flush(ribbon.vertices);
        set(P_time, time);
        set(P_strength, l.options.opacity * f.here.soft() * std::min(1.f, shown * 4));
        with(fire ? "Fire" : "Rainbow", [&] { ribbon.draw(); });
    }

  public:
    // When OBS closes.
    static void forget()
    {
        gs_effect_destroy(effect);
        effect = nullptr;
    }
    void clear()
    {
        for (auto &[_, m] : made)
            m.clearAll();
        made.clear();
        for (auto b : {&mesh, &hidden, &square, &bent, &spark, &ribbon, &billboard})
            b->clear();
        gs_texrender_destroy(solids);
        gs_texture_destroy(nothing);
        solids = nullptr;
        nothing = nullptr;
        made_ = false;
        solidW = solidH = 0;
        params = {};
        values = {};
        activeParams = 0;
        particles.clear();
    }

    // Copies turned squares of the picture next to each other, for the tracker.
    bool cut(gs_texture_t *image, unsigned iw, unsigned ih, const Crop &wide, const std::array<Crop, limit> &crops, unsigned faces)
    {
        if (!prepare())
            return false;
        auto out = square.writer();
        bool any = false;
        const float invW = 1.f / float(iw), invH = 1.f / float(ih);
        for (unsigned i = 0; i <= faces; ++i) {
            auto &c = i ? crops[i - 1] : wide;
            if (!(c.side > 0))
                continue;
            any = true;
            float size = i ? crop_size : wide_size, y = i ? float(wide_size + (i - 1) * crop_size) : 0;
            for (unsigned k = 0; k < 4; ++k) {
                float u = float(k & 1), v = float(k >> 1);
                auto p = c.map(u - .5f, v - .5f);
                out.set(i * 4 + k, {u * size, y + v * size, 0}, 0xffffffff, p.x * invW, p.y * invH, 0, 0);
            }
        }
        if (!any)
            return true;
        gs_vertexbuffer_flush(square.vertices);
        set(P_image, image);
        sized(1, 1);
        for (unsigned i = 0; i <= faces; ++i) {
            auto &c = i ? crops[i - 1] : wide;
            if (!(c.side > 0))
                continue;
            float size = i ? crop_size : wide_size;
            auto right = c.map(1 / size, 0) - c.map(0, 0), down = c.map(0, 1 / size) - c.map(0, 0);
            set(P_texel, right.x * invW, right.y * invH, down.x * invW, down.y * invH);
            with("Cut", [&] {
                gs_load_vertexbuffer(square.vertices);
                gs_load_indexbuffer(square.indices);
                gs_draw(GS_TRIS, i * 6, 6);
            });
        }
        return true;
    }

    // The tone of the whole picture, drawn where the caller set out to.
    void toned(gs_texture_t *image, const Tone &t, const PixelPass &pass, double seconds)
    {
        set(P_image, image);
        set(P_tone, t.gray, t.warm, t.contrast, t.bright);
        set(P_edge, t.edge);
        if (pass) {
            auto row = [&](Param key, const std::array<float, 4> &r) { set(key, r[0], r[1], r[2], r[3]); };
            row(P_redRow, pass.red);
            row(P_greenRow, pass.green);
            row(P_blueRow, pass.blue);
            // Where the wave is by now, worked out here: a float in the shader gets coarse on a long stream.
            auto &v = pass.wave;
            set(P_waveRow, v[0], v[1], 0, float(std::fmod(v[2] * seconds + v[3], 6.283185307179586)));
            row(P_gainRow, pass.gain);
            set(P_strength, pass.strength);
        }
        whole(pass ? "Custom" : "Tone", gs_texture_get_width(image), gs_texture_get_height(image));
    }

    // For what is behind a person (behind.h): the small picture for the model,
    void shrunk(gs_texture_t *image, unsigned tw, unsigned th)
    {
        set(P_image, image);
        set(P_texel, 1 / float(tw), 0, 0, 1 / float(th));
        whole("Cut", tw, th);
    }
    // the room without the people,
    void emptied(gs_texture_t *image, gs_texture_t *mask, unsigned tw, unsigned th)
    {
        set(P_image, image);
        set(P_cover, mask);
        set(P_texel, .5f / float(tw), 0, 0, .5f / float(th));
        whole("Emptied", tw, th);
    }
    // the same out of focus, one way at a time,
    void blurred(gs_texture_t *image, unsigned tw, unsigned th, float across, float down)
    {
        set(P_image, image);
        set(P_texel, across, down, 0, 0);
        whole("Blurred", tw, th);
    }
    // and the people in front of it.
    void behind(gs_texture_t *image, gs_texture_t *copy, gs_texture_t *mask, gs_texture_t *room, const Backdrop &of, unsigned tw, unsigned th)
    {
        set(P_image, image);
        set(P_tint, copy);
        set(P_cover, mask);
        set(P_room, room);
        set(P_texel, 1 / 256.f, 1 / 144.f, 0, 0);
        set(P_behind, of.clear, of.blur, of.dim, of.gray);
        whole("Behind", tw, th);
        // Not ours to keep.
        set(P_tint, nullptr);
        set(P_cover, nullptr);
        set(P_room, nullptr);
    }

    bool ready() { return prepare(); }

    // Keeps what is made in step with what was asked for.
    void update(const std::vector<Layer> &layers, const std::array<Shown, limit> &faces, float seconds)
    {
        dt = seconds;
        time = std::fmod(time + dt, 1000.f);
        for (auto &[_, m] : made)
            m.used = false;
        for (auto &l : layers) {
            auto &m = made[l.key];
            m.used = true;
            if (m.look != l.look) {
                auto fades = m.when;
                m.clearAll();
                m = {};
                m.used = true;
                m.when = fades;
                m.look = l.look;
                auto &look = *l.look;
                if (!look.image.rgba.empty()) {
                    auto data = look.image.rgba.data();
                    m.sheet = gs_texture_create(look.image.w, look.image.h, GS_RGBA, 1, &data, 0);
                }
                if (!look.solid.vertices.empty())
                    m.solid.create(look.solid.vertices.size(), look.solid.indices.data(), look.solid.indices.size(), true, false, look.solid.vertices.data());
                if (!look.clear.vertices.empty())
                    m.clear.create(look.clear.vertices.size(), look.clear.indices.data(), look.clear.indices.size(), true, false, look.clear.vertices.data());
                for (size_t i = 0; i < 3; ++i)
                    if (!look.paint[i].rgba.empty()) {
                        auto from = static_cast<const uint8_t *>(look.paint[i].rgba.data());
                        m.paint[i] = gs_texture_create(uint32_t(look.paint[i].w), uint32_t(look.paint[i].h), GS_RGBA, 1, &from, 0);
                    }
                for (unsigned i = 0; i < limit; ++i) {
                    m.bends[i].resize(look.bends.size());
                    m.magic[i].resize(look.magic.size());
                    m.due[i].assign(look.magic.size(), .9f);
                }
            }
            if (l.picture && !load(m, l.picture)) {
                gs_texrender_destroy(m.picture);
                m.picture = nullptr;
            }
            auto on = [](int when, unsigned active) { return when < 0 || (active >> when & 1); };
            for (unsigned i = 0; i < limit; ++i) {
                m.when[i].step(faces[i].serial && !l.left && on(m.look->when, faces[i].active), dt, .22f);
                for (size_t k = 0; k < m.bends[i].size(); ++k)
                    m.bends[i][k].step(on(m.look->bends[k].when, faces[i].active), dt, .18f);
                for (size_t k = 0; k < m.magic[i].size(); ++k)
                    m.magic[i][k].step(on(m.look->magic[k].when, faces[i].active), dt, .30f);
            }
        }
        bool anySolid = false;
        for (auto it = made.begin(); it != made.end();) {
            if (it->second.used) {
                anySolid |= it->second.solid.vertices != nullptr || it->second.clear.vertices != nullptr ||
                            it->second.picture != nullptr || it->second.sheet != nullptr;
                ++it;
            } else {
                it->second.clearAll();
                it = made.erase(it);
            }
        }
        if (!anySolid && solids) {
            gs_texrender_destroy(solids);
            solids = nullptr;
            solidW = solidH = 0;
        }
    }

    // As if these had been on for a while.
    void settle(const std::vector<Layer> &layers, const std::array<Shown, limit> &faces, float width, float height)
    {
        w = width;
        h = height;
        for (int i = 0; i < 45; ++i) {
            update(layers, faces, 1.f / 30);
            fly(faces, layers);
        }
    }

    // Draws on the current target, over the camera's picture, which is already there.
    void draw(gs_texture_t *image, float width, float height, const std::array<Shown, limit> &faces, const std::vector<Layer> &layers, float light)
    {
        w = width;
        h = height;
        std::vector<Made *> active(layers.size());
        for (size_t i = 0; i < layers.size(); ++i) {
            auto it = made.find(layers[i].key);
            active[i] = it == made.end() ? nullptr : &it->second;
        }
        set(P_light, light);
        sized(w, h);
        gs_blend_state_push();
        gs_enable_blending(true);
        gs_blend_function_separate(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA, GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
        const float invW = 1.f / w, invH = 1.f / h;
        for (unsigned i = 0; i < limit; ++i) {
            auto &f = faces[i];
            if (f.here.value <= 0)
                continue;
            auto bends = bending(f, i, layers, active);
            if (!bends.all.empty()) {
                float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
                for (auto &b : bends.all) {
                    float rx = std::abs(b.a) * b.rx + std::abs(b.b) * b.ry, ry = std::abs(b.c) * b.rx + std::abs(b.d) * b.ry;
                    x0 = std::min(x0, b.at.x - rx);
                    x1 = std::max(x1, b.at.x + rx);
                    y0 = std::min(y0, b.at.y - ry);
                    y1 = std::max(y1, b.at.y + ry);
                }
                x0 = std::max(x0, 0.f);
                y0 = std::max(y0, 0.f);
                x1 = std::min(x1, w);
                y1 = std::min(y1, h);
                if (x1 > x0 && y1 > y0) {
                    auto out = bent.writer();
                    const float dx = (x1 - x0) / grid, dy = (y1 - y0) / grid;
                    for (unsigned y = 0; y <= grid; ++y)
                        for (unsigned x = 0; x <= grid; ++x) {
                            Point p{x0 + dx * float(x), y0 + dy * float(y), 0};
                            auto from = bends.from(p);
                            out.set(size_t(y) * (grid + 1) + x, p, 0xffffffff, from.x * invW, from.y * invH, 0, 0);
                        }
                    gs_vertexbuffer_flush(bent.vertices);
                    set(P_image, image);
                    with("Plain", [&] { bent.draw(); });
                }
            }
            paints(f, i, bends, image, layers, active);
        }
        float x0, y0, x1, y1;
        unsigned tw, th;
        gs_matrix_push();
        const bool drawn = solid(faces, layers, active, x0, y0, x1, y1, tw, th);
        gs_matrix_pop();
        if (drawn) {
            auto texture = gs_texrender_get_texture(solids);
            set(P_image, texture);
            auto out = square.writer();
            for (unsigned k = 0; k < 4; ++k) {
                float u = float(k & 1), v = float(k >> 1);
                out.set(k, {x0 + (x1 - x0) * u, y0 + (y1 - y0) * v, 0}, 0xffffffff, u, v, 0, 0);
            }
            // Four points of the larger drawing to one of the picture.
            gs_vertexbuffer_flush(square.vertices);
            with("Plain", [&] { square.draw(6); });
        }
        effects(faces, layers);
        gs_load_vertexbuffer(nullptr);
        gs_load_indexbuffer(nullptr);
        gs_blend_state_pop();
    }

    static const std::array<Point, mesh_points> &normals()
    {
        static const auto all = [] {
            std::array<Point, mesh_points> out{};
            for (unsigned t = 0; t < mesh_triangles; ++t) {
                auto k = mesh_indices + t * 3;
                auto n = (canonical(k[1]) - canonical(k[0])).cross(canonical(k[2]) - canonical(k[0]));
                for (int j = 0; j < 3; ++j)
                    out[k[j]] = out[k[j]] + n;
            }
            for (auto &n : out)
                n = n * (1 / std::max(n.length(), 1e-6f));
            return out;
        }();
        return all;
    }
    // Paint ends softly at the outline of the face.
    static const std::array<float, mesh_points> &rim()
    {
        static const auto all = [] {
            std::array<float, mesh_points> out{};
            out.fill(1);
            for (unsigned i : {356u, 389u, 251u, 284u, 332u, 297u, 338u, 10u, 109u, 67u, 103u, 54u, 21u, 162u, 127u, 234u, 93u, 132u, 58u, 172u, 136u, 150u, 149u, 176u, 148u, 152u, 377u, 400u, 378u, 379u, 365u, 397u, 288u, 361u, 323u, 454u})
                out[i] = 0;
            return out;
        }();
        return all;
    }
};
} // namespace face
