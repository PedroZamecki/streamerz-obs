// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "worker.h"
#include <obs-module.h>
#ifdef _WIN32
#include <d3d11.h>
#else
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#endif

namespace face
{
// Query completion without flushing or waiting. Only map an older frame once
// the device has completed the copy. One outstanding copy bounds memory.
struct Fence {
#ifdef _WIN32
    ID3D11Query *query = nullptr;
    ID3D11DeviceContext *context = nullptr;
    bool insert()
    {
        if (!query) {
            auto *device = static_cast<ID3D11Device *>(gs_get_device_obj());
            D3D11_QUERY_DESC desc{D3D11_QUERY_EVENT, 0};
            if (!device || FAILED(device->CreateQuery(&desc, &query)))
                return false;
            device->GetImmediateContext(&context);
        }
        context->End(query);
        return true;
    }
    bool ready() const { return context->GetData(query, nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK; }
    void clear()
    {
        if (query)
            query->Release();
        if (context)
            context->Release();
        query = nullptr;
        context = nullptr;
    }
#else
    GLsync sync = nullptr;
    bool insert()
    {
        clear();
        sync = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        return sync != nullptr;
    }
    bool ready() const
    {
        auto result = glClientWaitSync(sync, 0, 0);
        return result == GL_ALREADY_SIGNALED || result == GL_CONDITION_SATISFIED;
    }
    void clear()
    {
        if (sync)
            glDeleteSync(sync);
        sync = nullptr;
    }
#endif
};

inline void sprite(gs_texture_t *texture, unsigned w, unsigned h)
{
    auto effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
    gs_effect_set_texture(gs_effect_get_param_by_name(effect, "image"), texture);
    while (gs_effect_loop(effect, "Draw"))
        gs_draw_sprite(texture, 0, w, h);
}

inline gs_texture_t *render(gs_texrender_t *&buffer, unsigned w, unsigned h, obs_source_t *filter,
                            gs_texture_t *texture)
{
    if (!buffer)
        buffer = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
    if (!buffer)
        return nullptr;
    gs_texrender_reset(buffer);
    if (!gs_texrender_begin_with_color_space(buffer, w, h, GS_CS_SRGB))
        return nullptr;
    gs_blend_state_push();
    gs_reset_blend_state();
    vec4 blank{};
    gs_clear(GS_CLEAR_COLOR, &blank, 0, 0);
    gs_ortho(0, float(w), 0, float(h), -100, 100);
    if (texture)
        sprite(texture, w, h);
    else
        obs_source_skip_video_filter(filter);
    gs_blend_state_pop();
    gs_texrender_end(buffer);
    return gs_texrender_get_texture(buffer);
}

struct Capture {
    gs_texrender_t *full = nullptr, *small = nullptr;
    gs_stagesurf_t *stage = nullptr;
    Fence fence;
    uint64_t staged = 0, next = 0, videoFrame = 0;
    // Drop native queries on device loss. OBS rebuilds its own resources.
    void lost()
    {
        fence.clear();
        staged = next = 0;
    }
    void clear()
    {
        fence.clear();
        gs_stagesurface_destroy(stage);
        gs_texrender_destroy(full);
        gs_texrender_destroy(small);
        *this = {};
    }
    bool shrink(gs_texture_t *texture, uint64_t now, unsigned rate)
    {
        if (!stage)
            stage = gs_stagesurface_create(width, height, GS_RGBA);
        auto image = render(small, width, height, nullptr, texture);
        if (!stage || !image)
            return false;
        gs_stage_texture(stage, image);
        if (!fence.insert())
            return false;
        videoFrame = obs_get_video_frame_time();
        staged = now;
        next = now + 1000000000 / rate;
        return true;
    }
    bool poll(Worker &worker, uint64_t now, unsigned faces)
    {
        if (!staged || now == staged || (videoFrame && videoFrame == obs_get_video_frame_time()))
            return true;
        if (!fence.ready())
            return now - staged < 500000000;
        uint8_t *pixels;
        uint32_t stride;
        if (!gs_stagesurface_map(stage, &pixels, &stride))
            return false;
        if (now - staged < 250000000)
            worker.offer(pixels, stride, faces, staged);
        gs_stagesurface_unmap(stage);
        staged = 0;
        return true;
    }
};
} // namespace face
