// SPDX-License-Identifier: GPL-2.0-or-later
// The picture of a scene as OBS draws it, for the Stream page. The picture OBS just composed is copied small
// into a texture Streamerz shows as it is (share.cpp), so it never leaves the graphics card. Where that can't
// be, it is copied into memory shared with Streamerz. No encoding, no page drawn a second time.
//
// Streamerz asks for each picture by raising `want`, and may ask for the next one while it shows this one:
// picture number `seq` is in place `seq % slots`, and another place is written. With nothing asked, nothing
// is drawn: a view nobody reads costs one comparison a frame, lets its scene go after two seconds and closes
// after thirty.
#include "streamerz.h"
#include "share.h"
#include <graphics/vec4.h>
#include <util/platform.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace {
constexpr uint32_t MAGIC = 0x57565A53; // "SZVW"
constexpr size_t PIXELS = 64;          // where the picture starts
constexpr size_t MAX_VIEWS = 6;
constexpr uint32_t MAX_EDGE = 1920;
constexpr uint64_t IDLE = 2'000'000'000, GONE = 30'000'000'000;

// Shared with Streamerz, which writes `want` and reads the rest. Two pictures follow, BGRA, `stride` bytes a
// row, unless they are textures.
struct Header {
    uint32_t magic, width, height, stride;
    std::atomic<uint64_t> want, seq;
};
static_assert(sizeof(Header) <= PIXELS && std::atomic<uint64_t>::is_always_lock_free);

// Memory another program of this user can open by name. The name goes with it.
class Shared {
public:
    std::string name;
    uint8_t *data = nullptr;

    explicit Shared(size_t bytes) : size(bytes)
    {
        std::random_device random;
        char id[40];
        snprintf(id, sizeof id, "streamerz-view-%08x%08x%08x", random(), random(), random());
#ifdef _WIN32
        name = std::string("Local\\") + id;
        handle = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, static_cast<DWORD>(size),
                                    name.c_str());
        if (handle)
            data = static_cast<uint8_t *>(MapViewOfFile(handle, FILE_MAP_ALL_ACCESS, 0, 0, size));
#else
        name = std::string("/") + id;
        const int file = shm_open(name.c_str(), O_CREAT | O_EXCL | O_RDWR, 0600);
        if (file < 0)
            return;
        if (ftruncate(file, static_cast<off_t>(size)) == 0) {
            void *at = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
            data = at == MAP_FAILED ? nullptr : static_cast<uint8_t *>(at);
        }
        close(file);
#endif
    }
    ~Shared()
    {
#ifdef _WIN32
        if (data)
            UnmapViewOfFile(data);
        if (handle)
            CloseHandle(handle);
#else
        if (data)
            munmap(data, size);
        shm_unlink(name.c_str());
#endif
    }
    Shared(const Shared &) = delete;
    Shared &operator=(const Shared &) = delete;

private:
    size_t size;
#ifdef _WIN32
    HANDLE handle = nullptr;
#endif
};

struct View {
    std::unique_ptr<Shared> memory;
    obs_weak_source_t *scene = nullptr;
    uint32_t width, height;
    // Set before the view is known to the graphics thread, and freed by it.
    streamerz::Textures textures;
    // Graphics thread only.
    gs_texrender_t *drawn = nullptr;
    gs_stagesurf_t *stage = nullptr;
    bool staged = false, showing = false;
    uint64_t asked = 0;
    // The last time a picture was asked for, and whether Streamerz closed the view.
    std::atomic<uint64_t> alive{0};
    std::atomic<bool> closed{false};

    Header &header() { return *reinterpret_cast<Header *>(memory->data); }
    ~View() { obs_weak_source_release(scene); }
};

std::mutex lock;
std::vector<std::shared_ptr<View>> views;
std::atomic<size_t> open_views{0};
bool hooked = false;

// A browser or a capture draws only while something shows it.
void show(View &view, obs_source_t *scene, bool on)
{
    if (view.showing == on || !scene)
        return;
    view.showing = on;
    on ? obs_source_inc_showing(scene) : obs_source_dec_showing(scene);
}

#if LIBOBS_API_MAJOR_VER >= 31
// The canvas that already drew this scene for this very frame, when it is the scene it shows. Its picture is
// then copied as it is: drawing the scene again would draw every overlay, filter and capture a second time.
obs_canvas_t *showing(obs_source_t *scene)
{
    obs_canvas_t *canvas = obs_source_get_canvas(scene);
    obs_video_info info;
    if (!canvas || !obs_canvas_get_video_info(canvas, &info)) {
        obs_canvas_release(canvas);
        return nullptr;
    }
    // A canvas shows its scene through a transition, or alone.
    obs_source_t *shown = obs_canvas_get_channel(canvas, 0);
    if (shown && obs_source_get_type(shown) == OBS_SOURCE_TYPE_TRANSITION) {
        obs_source_t *inside = obs_transition_get_active_source(shown);
        obs_source_release(shown);
        shown = inside;
    }
    const bool same = shown == scene;
    obs_source_release(shown);
    if (same)
        return canvas;
    obs_canvas_release(canvas);
    return nullptr;
}
#endif

// The picture its canvas finished for this frame. False when it shows another scene.
bool render_shown(obs_source_t *scene)
{
#if LIBOBS_API_MAJOR_VER >= 31
    if (obs_canvas_t *canvas = showing(scene)) {
        obs_canvas_t *main = obs_get_main_canvas();
        canvas == main ? obs_render_main_texture_src_color_only() : obs_render_canvas_texture_src_color_only(canvas);
        obs_canvas_release(main);
        obs_canvas_release(canvas);
        return true;
    }
#endif
    return false;
}

void prepare(uint32_t width, uint32_t height)
{
    vec4 black;
    vec4_set(&black, 0.f, 0.f, 0.f, 1.f);
    gs_clear(GS_CLEAR_COLOR, &black, 0.f, 0);
    gs_ortho(0.f, static_cast<float>(width), 0.f, static_cast<float>(height), -100.f, 100.f);
}

// The scene as OBS draws it, into a texture of this view's.
gs_texture_t *draw_scene(View &view, obs_source_t *scene, uint32_t width, uint32_t height)
{
    if (!view.drawn)
        view.drawn = gs_texrender_create(GS_BGRA, GS_ZS_NONE);
    if (!view.drawn)
        return nullptr;
    gs_texrender_reset(view.drawn);
    if (!gs_texrender_begin_with_color_space(view.drawn, view.width, view.height, GS_CS_SRGB))
        return nullptr;
    prepare(width, height);
    gs_blend_state_push();
    if (!render_shown(scene)) {
        gs_reset_blend_state();
        obs_source_video_render(scene);
    }
    gs_blend_state_pop();
    gs_texrender_end(view.drawn);
    return gs_texrender_get_texture(view.drawn);
}

// Into the texture Streamerz shows next: on the card, nothing is read back. OBS draws in sRGB, which the plain
// format other programs can open doesn't do, so the finished picture is moved as it is.
void hand_over(View &view, gs_texture_t *drawn)
{
    const uint64_t next = view.header().seq.load(std::memory_order_relaxed) + 1;
    gs_texture_t *before = gs_get_render_target();
    gs_zstencil_t *depth = gs_get_zstencil_target();
    const gs_color_space space = gs_get_color_space();
    gs_viewport_push();
    gs_projection_push();
    gs_matrix_push();
    gs_matrix_identity();
    gs_set_render_target_with_color_space(view.textures.drawn[next % streamerz::SLOTS], nullptr, GS_CS_SRGB);
    gs_set_viewport(0, 0, static_cast<int>(view.width), static_cast<int>(view.height));
    prepare(view.width, view.height);
    gs_effect_t *effect = obs_get_base_effect(OBS_EFFECT_DEFAULT);
    gs_effect_set_texture(gs_effect_get_param_by_name(effect, "image"), drawn);
    gs_blend_state_push();
    gs_enable_blending(false);
    while (gs_effect_loop(effect, "Draw"))
        gs_draw_sprite(drawn, 0, view.width, view.height);
    gs_blend_state_pop();
    gs_set_render_target_with_color_space(before, depth, space);
    gs_matrix_pop();
    gs_projection_pop();
    gs_viewport_pop();
}

void draw(View &view, obs_source_t *scene)
{
    const uint32_t width = obs_source_get_width(scene), height = obs_source_get_height(scene);
    if (!width || !height)
        return;
    const bool shared = view.textures.drawn[0];
    if (!shared && !view.stage)
        view.stage = gs_stagesurface_create(view.width, view.height, GS_BGRA);
    gs_texture_t *drawn = shared || view.stage ? draw_scene(view, scene, width, height) : nullptr;
    if (!drawn)
        return;
    shared ? hand_over(view, drawn) : gs_stage_texture(view.stage, drawn);
    view.staged = true;
}

void copy(View &view)
{
    uint8_t *from = nullptr;
    uint32_t line = 0;
    view.staged = false;
    if (view.textures.drawn[0]) {
        // A frame went by since it was drawn, so the card is done with it.
        view.header().seq.fetch_add(1, std::memory_order_release);
        return;
    }
    if (!gs_stagesurface_map(view.stage, &from, &line))
        return;
    Header &header = view.header();
    const uint64_t next = header.seq.load(std::memory_order_relaxed) + 1;
    uint8_t *to = view.memory->data + PIXELS + (next % 2) * size_t{header.stride} * view.height;
    for (uint32_t y = 0; y < view.height; y++)
        memcpy(to + size_t{y} * header.stride, from + size_t{y} * line, header.stride);
    gs_stagesurface_unmap(view.stage);
    header.seq.store(next, std::memory_order_release);
}

void release(View &view, obs_source_t *scene)
{
    show(view, scene, false);
    gs_texrender_destroy(view.drawn);
    gs_stagesurface_destroy(view.stage);
    streamerz::textures_free(view.textures);
    view.drawn = nullptr;
    view.stage = nullptr;
    view.staged = false;
}

// After OBS drew its own frame, on its graphics thread.
void rendered(void *)
{
    if (!open_views.load(std::memory_order_relaxed))
        return;
    const uint64_t now = os_gettime_ns();
    // A request being answered holds the lock for a moment: this frame is then left out, never waited for.
    std::unique_lock held(lock, std::try_to_lock);
    if (!held)
        return;
    for (size_t i = views.size(); i-- > 0;) {
        View &view = *views[i];
        obs_source_t *scene = obs_weak_source_get_source(view.scene);
        const uint64_t quiet = now - std::min(now, view.alive.load());
        if (!scene || view.closed || quiet > GONE) {
            release(view, scene);
            views.erase(views.begin() + static_cast<long>(i));
            open_views = views.size();
        } else {
            // One frame draws, the next one copies: the card is never waited for.
            const uint64_t want = view.header().want.load(std::memory_order_acquire);
            if (view.staged)
                copy(view);
            if (want != view.asked) {
                view.asked = want;
                view.alive = now;
                show(view, scene, true);
                draw(view, scene);
            } else if (quiet > IDLE) {
                show(view, scene, false);
            }
        }
        obs_source_release(scene);
    }
}
} // namespace

namespace streamerz {
void view_open(obs_data_t *in, obs_data_t *out, void *)
{
    const char *state = "failed";
    const char *uuid = obs_data_get_string(in, "sceneUuid");
    const long long edge = obs_data_get_int(in, "maxEdge");
    obs_source_t *scene = *uuid ? obs_get_source_by_uuid(uuid) : nullptr;
    const uint32_t width = scene ? obs_source_get_width(scene) : 0, height = scene ? obs_source_get_height(scene) : 0;
    if (edge < 32 || edge > MAX_EDGE) {
        state = "invalid";
    } else if (!scene || !obs_source_is_scene(scene) || !width || !height) {
        state = "no_scene";
    } else {
        const double k = std::min(1.0, static_cast<double>(edge) / std::max(width, height));
        auto view = std::make_shared<View>();
        view->width = std::max(8u, static_cast<uint32_t>(width * k + .5));
        view->height = std::max(8u, static_cast<uint32_t>(height * k + .5));
        // A reader that names a socket takes textures, when both sides can.
        const char *socket = obs_data_get_string(in, "socket");
        if (*socket) {
            obs_enter_graphics();
            const bool made = streamerz::textures_make(view->textures, view->width, view->height);
            std::array<streamerz::Plane, streamerz::SLOTS> planes = view->textures.planes;
            if (made && streamerz::textures_send(view->textures, socket)) {
                obs_data_set_int(out, "format", view->textures.format);
                // As text: the numbers here are signed, and this one uses every bit.
                obs_data_set_string(out, "modifier", std::to_string(view->textures.modifier).c_str());
                obs_data_set_int(out, "slots", streamerz::SLOTS);
                obs_data_set_int(out, "rowBytes", planes[0].stride);
                obs_data_set_int(out, "offset", planes[0].offset);
            } else {
                streamerz::textures_free(view->textures);
            }
            obs_leave_graphics();
        }
        const uint32_t stride = view->width * 4;
        const size_t pictures = view->textures.drawn[0] ? 0 : 2 * size_t{stride} * view->height;
        view->memory = std::make_unique<Shared>(PIXELS + pictures);
        if (view->memory->data) {
            auto *header = new (view->memory->data) Header{};
            header->width = view->width;
            header->height = view->height;
            header->stride = stride;
            header->magic = MAGIC;
            view->scene = obs_source_get_weak_source(scene);
            view->alive = os_gettime_ns();
            const std::lock_guard held(lock);
            if (views.size() >= MAX_VIEWS) {
                state = "busy";
            } else {
                views.push_back(view);
                open_views = views.size();
                if (!hooked)
                    obs_add_main_rendered_callback(rendered, nullptr);
                hooked = true;
                state = "ready";
                obs_data_set_string(out, "name", view->memory->name.c_str());
                obs_data_set_int(out, "width", view->width);
                obs_data_set_int(out, "height", view->height);
                obs_data_set_int(out, "stride", stride);
            }
        }
        // Not kept: its textures go now.
        if (strcmp(state, "ready") != 0) {
            obs_enter_graphics();
            streamerz::textures_free(view->textures);
            obs_leave_graphics();
        }
    }
    obs_source_release(scene);
    obs_data_set_string(out, "state", state);
}

void view_close(obs_data_t *in, obs_data_t *out, void *)
{
    const std::string name = obs_data_get_string(in, "name");
    const char *state = "expired";
    const std::lock_guard held(lock);
    for (auto &view : views) {
        if (view->memory->name == name) {
            view->closed = true;
            state = "ready";
        }
    }
    obs_data_set_string(out, "state", state);
}

void view_stop()
{
    if (hooked)
        obs_remove_main_rendered_callback(rendered, nullptr);
    hooked = false;
    obs_enter_graphics();
    {
        const std::lock_guard held(lock);
        for (auto &view : views) {
            obs_source_t *scene = obs_weak_source_get_source(view->scene);
            release(*view, scene);
            obs_source_release(scene);
        }
        views.clear();
        open_views = 0;
    }
    obs_leave_graphics();
}
} // namespace streamerz
