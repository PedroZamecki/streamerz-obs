// SPDX-License-Identifier: GPL-2.0-or-later
// A camera that shows the drawn head, inside an isolated libobs, and the filter on it. No real camera is opened.
#pragma once
#include "filter.cpp"
#include "head.h"
#include "isolated.h"
#include <fstream>

namespace stage
{
using face::Point;
static unsigned w = 1280, h = 720;
static std::mutex lock;
static std::vector<fixture::Head> heads(1);
static std::atomic<bool> nobody{false};
static std::atomic<unsigned> slow{0}, looks{0}, alive{0}, active{0};
static std::atomic<uint64_t> now{1000000000};
static gs_texture_t *picture;
static obs_source_t *camera;

// Says exactly where the drawn head is, but only if its picture came through the graphics card and back.
struct Script : face::Tracker {
    Script() { ++alive; }
    ~Script() override { --alive; }
    face::Seen read(const face::Frame &frame) override
    {
        if (slow)
            os_sleep_ms(slow);
        ++looks;
        face::Seen seen;
        seen.light = .62f;
        std::lock_guard guard(lock);
        for (unsigned i = 0; i < heads.size() && !nobody; ++i) {
            auto &f = seen.faces[i] = heads[i].truth(frame.w, frame.h);
            f.serial = i + 1;
            for (unsigned k = 0; k < face::Count; ++k)
                f.scores[k] = active >> k & 1 ? 1.f : 0.f;
        }
        return seen;
    }
};

static void show(const std::vector<uint32_t> &pixels)
{
    obs_enter_graphics();
    if (picture && (gs_texture_get_width(picture) != w || gs_texture_get_height(picture) != h)) {
        gs_texture_destroy(picture);
        picture = nullptr;
    }
    auto data = reinterpret_cast<const uint8_t *>(pixels.data());
    if (!picture)
        picture = gs_texture_create(w, h, GS_RGBA, 1, &data, GS_DYNAMIC);
    else
        gs_texture_set_image(picture, data, w * 4, false);
    obs_leave_graphics();
}
static void open(void (*render)(void *, gs_effect_t *) = nullptr, bool async = false)
{
    obs_module_load();
    obs_source_info info{};
    info.id = "v4l2_input";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = async ? OBS_SOURCE_ASYNC_VIDEO : OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
    info.get_name = [](void *) { return "Synthetic"; };
    info.create = [](obs_data_t *, obs_source_t *s) -> void * { return s; };
    info.destroy = [](void *) {};
    info.get_width = [](void *) { return w; };
    info.get_height = [](void *) { return h; };
    info.video_render = render ? render : [](void *, gs_effect_t *) { face::sprite(picture, w, h); };
    if (async)
        info.video_render = nullptr;
    obs_register_source(&info);
    camera = obs_source_create(info.id, "Camera", nullptr, nullptr);
    check(camera, "a pretend camera");
}
static std::string ask(const std::string &json)
{
    auto in = obs_data_create_from_json(json.c_str()), out = obs_data_create();
    check(in, "a request in JSON");
    obs_data_set_string(in, "source", "Camera");
    face::request(in, out, nullptr);
    std::string answer = obs_data_get_json(out);
    obs_data_release(in);
    obs_data_release(out);
    return answer;
}
static bool says(const std::string &answer, const char *what)
{
    return answer.find(what) != std::string::npos;
}
static face::Filter *filter()
{
    auto source = obs_source_get_filter_by_name(camera, face::title);
    auto f = source ? static_cast<face::Filter *>(obs_obj_get_data(source)) : nullptr;
    obs_source_release(source);
    return f;
}

// One picture of the camera with its filter, as a scene shows it.
static std::vector<uint32_t> frame(bool read = true)
{
    static gs_texrender_t *output;
    static gs_stagesurf_t *copy;
    std::vector<uint32_t> pixels;
    obs_enter_graphics();
    if (auto f = face::by_hand ? filter() : nullptr)
        f->tick();
    if (!output)
        output = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
    if (copy && (gs_stagesurface_get_width(copy) != w || gs_stagesurface_get_height(copy) != h)) {
        gs_stagesurface_destroy(copy);
        copy = nullptr;
    }
    if (!copy)
        copy = gs_stagesurface_create(w, h, GS_RGBA);
    gs_texrender_reset(output);
    check(gs_texrender_begin_with_color_space(output, w, h, GS_CS_SRGB), "a place to draw");
    vec4 clear;
    vec4_zero(&clear);
    gs_clear(GS_CLEAR_COLOR, &clear, 0, 0);
    gs_ortho(0, float(w), 0, float(h), -100, 100);
    obs_source_video_render(camera);
    gs_texrender_end(output);
    // As OBS does after each picture: the driver keeps what it drew with until then.
    gs_flush();
    if (read) {
        pixels.resize(size_t(w) * h);
        gs_stage_texture(copy, gs_texrender_get_texture(output));
        uint8_t *p;
        uint32_t stride;
        check(gs_stagesurface_map(copy, &p, &stride), "read the picture");
        for (unsigned y = 0; y < h; ++y)
            memcpy(pixels.data() + size_t(y) * w, p + size_t(y) * stride, w * 4);
        gs_stagesurface_unmap(copy);
    }
    obs_leave_graphics();
    return pixels;
}
// Draws for some pictures of 1/30 s. When waiting, each copy is ready for the next picture and each look has its
// answer before it, so that every run is the same on every computer.
static void run(unsigned pictures, bool wait = true)
{
    auto staged = [] {
        auto f = filter();
        obs_enter_graphics();
        auto at = f ? f->capture.staged : 0;
        obs_leave_graphics();
        return at;
    };
    for (unsigned i = 0; i < pictures; ++i) {
        now += 33333333;
        auto before = looks.load();
        auto at = wait ? staged() : 0;
        frame(wait);
        if (!wait) {
            os_sleep_ms(1);
            continue;
        }
        for (unsigned k = 0; at && staged() != at && looks == before && k < 1000; ++k)
            os_sleep_ms(1);
        if (at)
            os_sleep_ms(1);
    }
}
static void write(const std::string &path, const std::vector<uint32_t> &pixels, unsigned width, unsigned height)
{
    std::ofstream file(path, std::ios::binary);
    file << "P6\n" << width << " " << height << "\n255\n";
    std::vector<char> row(size_t(width) * 3);
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x)
            for (unsigned k = 0; k < 3; ++k)
                row[x * 3 + k] = char(pixels[size_t(y) * width + x] >> (8 * k) & 255);
        file.write(row.data(), std::streamsize(row.size()));
    }
    check(bool(file), "write a picture");
}
static void close()
{
    obs_source_release(camera);
    camera = nullptr;
    obs_wait_for_destroy_queue();
    obs_enter_graphics();
    gs_texture_destroy(picture);
    obs_leave_graphics();
    obs_module_unload();
}
} // namespace stage
