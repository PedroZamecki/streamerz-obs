// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "draw.h"

namespace face
{
// Reuse an image already in OBS. No path, decoder, file watcher or second copy
// on the CPU. Only a still image input is accepted, never an arbitrary scene.
using Weak = std::shared_ptr<obs_weak_source_t>;
inline Weak image_source(const char *name)
{
    Weak weak;
    auto source = obs_get_source_by_name(name);
    if (source && !strcmp(obs_source_get_unversioned_id(source), "image_source"))
        weak.reset(obs_source_get_weak_source(source), obs_weak_source_release);
    obs_source_release(source);
    return weak;
}

struct Picture {
    gs_texrender_t *buffer = nullptr;
    gs_effect_t *effect = nullptr;
    void clear()
    {
        gs_texrender_destroy(buffer);
        gs_effect_destroy(effect);
        *this = {};
    }

    bool load(const Weak &weak)
    {
        auto source = obs_weak_source_get_source(weak.get());
        if (!source)
            return false;
        unsigned w = obs_source_get_width(source), h = obs_source_get_height(source);
        if (w && h && !buffer)
            buffer = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
        bool ok = false;
        if (w && h && buffer) {
            float shrink = std::min(1.f, 1024.f / std::max(w, h));
            gs_texrender_reset(buffer);
            if (gs_texrender_begin_with_color_space(buffer, std::max(1u, unsigned(w * shrink)),
                                                    std::max(1u, unsigned(h * shrink)), GS_CS_SRGB)) {
                vec4 blank{};
                gs_clear(GS_CLEAR_COLOR, &blank, 0, 0);
                gs_ortho(0, float(w), 0, float(h), -100, 100);
                obs_source_video_render(source);
                gs_texrender_end(buffer);
                ok = true;
            }
        }
        obs_source_release(source);
        if (ok && !effect)
            effect = gs_effect_create(R"effect(
uniform float4x4 ViewProj;
uniform texture2d image;
uniform float4 tint;
sampler_state linearSampler { Filter = Linear; AddressU = Clamp; AddressV = Clamp; };
struct Vertex { float4 pos : POSITION; float2 uv : TEXCOORD0; };
Vertex transform(Vertex v) {
    Vertex o;
    o.pos = mul(float4(v.pos.xyz, 1.0), ViewProj);
    o.uv = v.uv;
    return o;
}
float4 shade(Vertex v) : TARGET { return image.Sample(linearSampler, v.uv) * tint; }
technique Draw { pass { vertex_shader = transform(v); pixel_shader = shade(v); } }
)effect",
                                      "streamerz-picture.effect", nullptr);
        return ok && effect;
    }

    void draw(const Draw &face, const Options &o, unsigned point)
    {
        auto texture = gs_texrender_get_texture(buffer);
        auto axis = face.point(263) - face.point(33);
        float span = axis.length() * o.size;
        float angle = std::atan2(axis.y, axis.x) + o.angle * .017453293f;
        Point u{std::cos(angle) * span, std::sin(angle) * span};
        Point v{-u.y, u.x};
        auto center = face.point(point) + u * o.x + v * o.y;
        v = v * (float(gs_texture_get_height(texture)) / gs_texture_get_width(texture));
        auto channel = [&](unsigned shift) { return ((o.tint >> shift) & 255) * (o.opacity / 255); };
        vec4 tint;
        vec4_set(&tint, channel(16), channel(8), channel(0), o.opacity);
        gs_effect_set_vec4(gs_effect_get_param_by_name(effect, "tint"), &tint);
        gs_effect_set_texture(gs_effect_get_param_by_name(effect, "image"), texture);
        while (gs_effect_loop(effect, "Draw")) {
            gs_render_start(false);
            for (unsigned i : {0, 1, 2, 3}) {
                float x = float(i & 1), y = float(i >> 1);
                auto p = center + u * (x - .5f) + v * (y - .5f);
                gs_texcoord(x, y, 0);
                gs_vertex2f(p.x, p.y);
            }
            gs_render_stop(GS_TRISTRIP);
        }
    }
};
} // namespace face
