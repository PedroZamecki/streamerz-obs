// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "compute.h"
#include "scene.h"
#include "worker.h"
#ifdef _WIN32
#include <d3d11.h>
#include <dxgi1_2.h>
#else
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#endif

namespace face
{
// Only map after the device has completed the copy. The usual poll never
// waits. For the current picture the fence and worker share one deadline.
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
    void wait(uint64_t ns) const
    {
        if (ns < 1000000 || ready())
            return;
        auto device = static_cast<ID3D11Device *>(gs_get_device_obj());
        IDXGIDevice2 *queue = nullptr;
        if (!device || FAILED(device->QueryInterface(IID_PPV_ARGS(&queue))))
            return;
        auto event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (event) {
            if (SUCCEEDED(queue->EnqueueSetEvent(event)))
                WaitForSingleObject(event, DWORD(ns / 1000000));
            CloseHandle(event);
        }
        queue->Release();
    }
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
    void wait(uint64_t ns) const { glClientWaitSync(sync, GL_SYNC_FLUSH_COMMANDS_BIT, ns); }
    void clear()
    {
        if (sync)
            glDeleteSync(sync);
        sync = nullptr;
    }
#endif
};

struct Capture {
    gs_texrender_t *atlas = nullptr;
    gs_stagesurf_t *stage = nullptr;
    // Runs the models, when it can: then no picture is copied back.
    std::shared_ptr<Card> card;
    Card::Answer answer;
    bool counted = false;
    Fence fence;
    Frame about;
    unsigned looks = 0, rows = 0;
    uint64_t staged = 0, next = 0;
    // On a lost device only the queries are ours to drop. OBS makes its own things again.
    void lost()
    {
        fence.clear();
        answer.clear();
        if (card)
            card->lost();
        card = nullptr;
        staged = next = 0;
    }
    // Still being made, on the tracker's thread.
    bool waiting() const { return card && !card->ready() && !card->failed(); }
    void clear()
    {
        fence.clear();
        answer.clear();
        gs_stagesurface_destroy(stage);
        gs_texrender_destroy(atlas);
        *this = {};
    }
    // Asks the card for the places to look at. Its answer is read some picture later.
    bool take(Scene &scene, gs_texture_t *image, unsigned w, unsigned h, uint64_t now, const Result &last, unsigned faces, bool expressions, unsigned hz, uint64_t issued = 0, unsigned smoothing = 50)
    {
        about = {};
        about.time = now;
        about.smoothing = smoothing;
        about.w = w;
        about.h = h;
        about.faces = faces;
        about.expressions = expressions;
        bool missing = false, any = false;
        for (unsigned i = 0; i < faces; ++i) {
            auto &m = last.tracks[i];
            if (m.serial && now - m.time < 500000000) {
                std::array<Point, points> at;
                auto pose = m.head(now);
                for (unsigned k = 0; k < points; ++k)
                    at[k] = pose.at(m.on(k));
                about.crops[i] = region(at);
            } else {
                about.crops[i] = now - last.time < 500000000 ? last.next[i] : Crop{};
            }
            missing |= !(about.crops[i].side > 0);
            any |= about.crops[i].side > 0;
        }
        // With a face in view, a look for one more only now and then.
        if (missing && (!any || looks % 8 == 0))
            about.wide = search(w, h, any ? looks / 8 : looks);
        ++looks;
        if (stage && rows != Frame::rows(faces)) {
            gs_stagesurface_destroy(stage);
            stage = nullptr;
        }
        rows = Frame::rows(faces);
        const bool on_card = card && card->ready();
        if (!stage && !on_card)
            stage = gs_stagesurface_create(crop_size, rows, GS_RGBA);
        if (!atlas)
            atlas = gs_texrender_create(on_card ? GS_RGBA_UNORM : GS_RGBA, GS_ZS_NONE);
        if (!(stage || on_card) || !atlas)
            return false;
        gs_texrender_reset(atlas);
        if (!gs_texrender_begin_with_color_space(atlas, crop_size, rows, GS_CS_SRGB))
            return false;
        gs_blend_state_push();
        gs_enable_blending(false);
        gs_ortho(0, crop_size, 0, float(rows), -100, 100);
        const bool cut = scene.cut(image, w, h, about.wide, about.crops, faces);
        gs_blend_state_pop();
        gs_texrender_end(atlas);
        if (!cut)
            return false;
        if (!on_card)
            gs_stage_texture(stage, gs_texrender_get_texture(atlas));
        else if (!card->run(gs_texrender_get_texture(atlas), about, answer))
            return false;
        counted = on_card;
        if (!fence.insert())
            return false;
        staged = issued ? issued : now;
        // Nobody there: a slower look is enough.
        // A little early, so that a picture that comes a moment sooner isn't left out.
        next = now + 900000000 / (any ? hz : std::min(hz, 10u));
        return true;
    }
    // `busy`: the worker is still on the last one, so this one waits for it.
    bool poll(Worker &worker, uint64_t now, bool busy = false)
    {
        if (!staged || (busy && now - staged < 250000000))
            return true;
        if (!fence.ready())
            return now - staged < 500000000;
        if (counted) {
            auto found = card ? card->map(answer) : nullptr;
            if (!found)
                return false;
            if (now - staged < 250000000)
                worker.offer(found, about);
            card->unmap(answer);
            staged = 0;
            return true;
        }
        uint8_t *pixels;
        uint32_t stride;
        if (!gs_stagesurface_map(stage, &pixels, &stride))
            return false;
        if (now - staged < 250000000)
            worker.offer(pixels, stride, about);
        gs_stagesurface_unmap(stage);
        staged = 0;
        return true;
    }
};
} // namespace face
