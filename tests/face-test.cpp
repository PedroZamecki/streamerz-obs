// SPDX-License-Identifier: GPL-2.0-or-later
#include "filter.cpp"
#include "head.h"
#include "timing.h"
#include "reference.h"
#ifdef STREAMERZ_MEASURE_TRACKER
#include "inference.h"
#endif
#include "isolated.h"
#include <fstream>
#include <set>
#include <chrono>
#ifdef _WIN32
#include <psapi.h>
#else
#include <unistd.h>
#endif

using namespace face;
static fixture::Head head;
static std::atomic<float> offset, tilt;
static std::atomic<bool> moving;
static fixture::Head pose()
{
    auto current = head;
    current.cx += offset.load();
    current.tilt = tilt.load();
    return current;
}
static std::atomic<unsigned> starts, samples, live;
static std::atomic<bool> blank;
static std::atomic<unsigned> slow;
static gs_texture_t *picture;
static unsigned w = 1280, h = 720;
static obs_source_t *camera;
struct Script : Tracker {
    Script()
    {
        ++starts;
        ++live;
    }
    ~Script() override { --live; }
    Faces read(const Frame &frame) override
    {
        if (slow)
            os_sleep_ms(slow.load());
        ++samples;
        Faces faces{};
        // Check that the staging texture really contains the head (RGBA) and
        // has not been inverted, left empty, or filled with the background.
        auto center = (width * 95 + 160) * 4;
        if (!blank && (moving || frame.rgba[center] > frame.rgba[center + 2]))
            faces[0] = pose().truth();
        return faces;
    }
};

#ifdef STREAMERZ_MEASURE_TRACKER
static std::atomic<unsigned> detected;
static std::atomic<uint64_t> latency;
static bool useGpu;
struct Measured : Tracker {
    std::unique_ptr<Tracker> runner = useGpu ? vulkan_tracker() : cpu_tracker();
    Faces read(const Frame &frame) override
    {
        check(bool(runner), "requested tracker available");
        auto faces = runner->read(frame);
        if (faces[0].serial) {
            latency += os_gettime_ns() - frame.time;
            ++detected;
        }
        ++samples;
        return faces;
    }
};
#endif

static void setup()
{
    obs_module_load();
    obs_source_info info{};
    info.id = "v4l2_input";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
    info.get_name = [](void *) { return "Synthetic"; };
    info.create = [](obs_data_t *, obs_source_t *s) -> void * { return s; };
    info.destroy = [](void *) {};
    info.get_width = [](void *) { return w; };
    info.get_height = [](void *) { return h; };
    info.video_render = [](void *, gs_effect_t *) {
        if (moving) {
            gs_matrix_push();
            gs_matrix_translate3f(pose().cx * w, head.cy * h, 0);
            gs_matrix_rotaa4f(0, 0, 1, tilt.load());
            gs_matrix_translate3f(-head.cx * w, -head.cy * h, 0);
        }
        sprite(picture, w, h);
        if (moving)
            gs_matrix_pop();
    };
    obs_register_source(&info);
    auto pixels = head.pixels(w, h);
    auto data = reinterpret_cast<const uint8_t *>(pixels.data());
    obs_enter_graphics();
    picture = gs_texture_create(w, h, GS_RGBA, 1, &data, 0);
    obs_leave_graphics();
    camera = obs_source_create(info.id, "Synthetic", nullptr, nullptr);
    check(picture && camera, "created synthetic source");
}

static std::string change(const char *preset, const char *op = "set", unsigned seconds = 0)
{
    auto in = obs_data_create(), out = obs_data_create();
    obs_data_set_string(in, "op", op);
    obs_data_set_string(in, "source", "Synthetic");
    obs_data_set_string(in, "preset", preset);
    obs_data_set_int(in, "seconds", seconds);
    request(in, out, nullptr);
    std::string state = obs_data_get_string(out, "state");
    check(!strstr(obs_data_get_json(out), "points") && !strstr(obs_data_get_json(out), "rgba"), "no face in answer");
    obs_data_release(in);
    obs_data_release(out);
    return state;
}

static gs_texrender_t *output;
static gs_stagesurf_t *copy;
static std::vector<uint32_t> frame(bool read)
{
    std::vector<uint32_t> pixels;
    obs_enter_graphics();
    if (!output) {
        output = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
        copy = gs_stagesurface_create(w, h, GS_RGBA);
    }
    gs_texrender_reset(output);
    check(gs_texrender_begin_with_color_space(output, w, h, GS_CS_SRGB), "output");
    vec4 background;
    vec4_set(&background, .046f, .049f, .125f, 1);
    gs_clear(GS_CLEAR_COLOR, &background, 0, 0);
    gs_ortho(0, float(w), 0, float(h), -100, 100);
    obs_source_video_render(camera);
    gs_texrender_end(output);
    if (read) {
        pixels.resize(w * h);
        gs_stage_texture(copy, gs_texrender_get_texture(output));
        uint8_t *p;
        uint32_t stride;
        check(gs_stagesurface_map(copy, &p, &stride), "read output");
        for (unsigned y = 0; y < h; ++y)
            memcpy(pixels.data() + y * w, p + y * stride, w * 4);
        gs_stagesurface_unmap(copy);
    }
    obs_leave_graphics();
    return pixels;
}
static double rss()
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS p{};
    GetProcessMemoryInfo(GetCurrentProcess(), &p, sizeof(p));
    return double(p.WorkingSetSize) / 1048576;
#else
    long pages = 0, resident = 0;
    std::ifstream("/proc/self/statm") >> pages >> resident;
    return double(resident) * sysconf(_SC_PAGESIZE) / 1048576;
#endif
}

static void measure(unsigned seconds)
{
    auto begin = os_gettime_ns();
    unsigned initial = samples;
    auto cpu = cpu_seconds();
    obs_enter_graphics();
    auto timing = std::make_unique<Timing>();
    obs_leave_graphics();
    double memory = rss();
    auto late = obs_get_lagged_frames();
    unsigned frames = 0, over = 0;
    uint64_t work = 0;
    while (os_gettime_ns() - begin < seconds * 1000000000ull) {
        auto start = os_gettime_ns();
        if (frames % 10 == 0 || frames % 10 == 8) {
            obs_enter_graphics();
            if (frames % 10 == 0)
                timing->begin();
            else
                timing->read();
            frame(false);
            if (frames % 10 == 0)
                timing->end();
            obs_leave_graphics();
        } else {
            frame(false);
        }
        work += os_gettime_ns() - start;
        auto deadline = begin + (++frames) * 1000000000ull / 30;
        if (deadline < os_gettime_ns())
            ++over;
        else
            os_sleepto_ns(deadline);
    }
    printf("720p30 seconds %u, frames %u, process CPU %.2f%%, RSS %.2f MiB (%+.2f), "
           "submit %.3f ms, late %u, OBS lagged %u, samples %u\n",
           seconds, frames, (cpu_seconds() - cpu) * 100 / seconds / std::max(1u, std::thread::hardware_concurrency()),
           rss(), rss() - memory, double(work) / frames / 1e6, over, obs_get_lagged_frames() - late, samples.load() - initial);
    if (timing->n)
        printf("GPU %.3f ms (%u samples)\n", timing->total / timing->n, timing->n);
    else
        printf("GPU unavailable\n");
    obs_enter_graphics();
    timing.reset();
    obs_leave_graphics();
}
static void save(const std::string &name, const std::vector<uint32_t> &pixels)
{
    auto path = std::getenv("FACE_PICTURES");
    if (!path)
        return;
    std::ofstream file(std::string(path) + "/" + name + ".rgba", std::ios::binary);
    file.write(reinterpret_cast<const char *>(pixels.data()), pixels.size() * 4);
    check(bool(file), "write picture");
}
int main(int argc, char **argv)
{
    Isolated obs(30);
    setup();
    for (unsigned variation = 0; variation < 8; ++variation) {
        fixture::Head h2;
        h2.light = variation & 1 ? .34f : 1.f;
        h2.dark = variation & 2;
        h2.glasses = variation & 4;
        h2.blur = variation & 2;
        h2.tilt = -.25f + .075f * variation;
        h2.scale = .12f + .024f * variation;
        auto pixels = h2.pixels(width, height);
        auto nose = h2.truth().points[1];
        auto at = [&](Point p) { return pixels[unsigned(p.y * height) * width + unsigned(p.x * width)]; };
        check((at(nose) & 255) > ((at(nose) >> 16) & 255), "known nose is on skin in each fixture");
    }
    check(change("kitten") == "no_runner" && !starts && !obs_source_filter_count(camera), "no model, no work");
    factory = []() -> std::unique_ptr<Tracker> { return std::make_unique<Script>(); };
    obs_enter_graphics();
    Capture capture;
    check(capture.shrink(picture, os_gettime_ns(), 15), "stage before device loss");
    capture.lost();
    check(!capture.staged && capture.shrink(picture, os_gettime_ns(), 15), "stage after device loss");
    capture.clear();
    obs_leave_graphics();
    auto raw = frame(true);
    save("base", raw);
    check(change("unknown") == "invalid" && !obs_source_filter_count(camera), "invalid unchanged");
    check(change("kitten") == "ready", "attach");
    check(frame(true) == raw && !starts, "nothing while hidden");
    obs_source_inc_showing(camera);
    for (int i = 0; i < 100 && (frame(true) == raw || !samples); ++i)
        os_sleep_ms(20);
    check(samples && frame(true) != raw, "staged frame reached worker and returned");
    auto art = parse(artwork);
    std::set<std::string> seen;
    for (const auto &l : art) {
        if (!seen.insert(l.id).second)
            continue;
        check(change(l.id.c_str()) == "ready", "apply");
        auto result = frame(true);
        save(l.id, result);
        unsigned changed = 0;
        for (unsigned j = 0; j < w * h; ++j) {
            if (result[j] == raw[j])
                continue;
            ++changed;
            if (l.shape == "warp")
                check(j % w > 490 && j % w < 790 && j / w > 200 && j / w < 520, "warp leaves background alone");
        }
        printf("%s %u pixels changed\n", l.id.c_str(), changed);
        check(changed > 30, "visible artwork");
        check(matches_reference(l.id, raw, result), "matches saved 720p gallery");
    }
    check(seen.size() == 13, "complete gallery");
    if (auto path = std::getenv("FACE_VIDEO")) {
        std::ofstream file(path, std::ios::binary);
        check(bool(file), "video pipe");
        moving = true;
        int i = 0;
        for (const auto &preset : seen) {
            check(change(preset.c_str()) == "ready", "video preset");
            for (int frame_no = 0; frame_no < 30; ++frame_no, ++i) {
                auto end = os_gettime_ns() + 33333333;
                offset = .059f * std::sin(.049f * i);
                tilt = .13f * std::sin(.082f * i);
                auto pixels = frame(true);
                file.write(reinterpret_cast<const char *>(pixels.data()), pixels.size() * 4);
                check(bool(file), "write frame");
                os_sleepto_ns(end);
            }
        }
        offset = tilt = 0;
        moving = false;
    }
    check(change("royal,midnight,rouge") == "ready", "stacked");
    if (argc > 1) {
        check(change("", "off") == "ready", "baseline");
        obs_wait_for_destroy_queue();
        unsigned seconds = unsigned(std::atoi(argv[1]));
        if (!seconds)
            return 1;
        printf("Off: ");
        measure(seconds / 2 + seconds % 2);
#ifdef STREAMERZ_MEASURE_TRACKER
        auto scripted = factory;
        useGpu = argc > 2 && !strcmp(argv[2], "--vulkan");
        factory = []() -> std::unique_ptr<Tracker> { return std::make_unique<Measured>(); };
        printf("%s: ", useGpu ? "Vulkan" : "CPU");
#else
        printf("Scripted: ");
#endif
        check(change("royal,midnight,rouge") == "ready", "benchmark");
        measure(std::max(1u, seconds / 2));
#ifdef STREAMERZ_MEASURE_TRACKER
        check(detected > 0 && frame(true) != raw, "live model draws the synthetic face");
        printf("Tracked %u frames, capture to inference %.2f ms\n", detected.load(), double(latency) / detected / 1e6);
        check(change("", "off") == "ready", "detach benchmark");
        factory = scripted;
        check(change("kitten") == "ready", "restore fixture");
#endif
    }
    blank = true;
    for (int i = 0; i < 25 && frame(true) != raw; ++i)
        os_sleep_ms(20);
    check(frame(true) == raw, "lost");
    blank = false;
    for (int i = 0; i < 25 && frame(true) == raw; ++i)
        os_sleep_ms(20);
    check(frame(true) != raw, "reacquired");
    obs_source_dec_showing(camera);
    os_sleep_ms(180);
    check(!live, "hide releases worker");
    obs_source_inc_showing(camera);
    w = 640;
    h = 360;
    frame(false);
    os_sleep_ms(70);
    frame(false);
    w = 1280;
    h = 720;
    check(change("midnight", "set", 1) == "ready", "temporary");
    frame(false);
    os_sleep_ms(1100);
    check(frame(true) == raw && !live, "expires even without drawing");
    check(change("", "off") == "ready" && !obs_source_filter_count(camera), "remove");
    slow = 160;
    check(change("kitten") == "ready", "restart");
    frame(false);
    os_sleep_ms(60);
    frame(false);
    obs_source_dec_showing(camera);
    obs_source_release(camera);
    obs_wait_for_destroy_queue();
    obs_enter_graphics();
    gs_texture_destroy(picture);
    gs_texrender_destroy(output);
    gs_stagesurface_destroy(copy);
    obs_leave_graphics();
    obs_wait_for_destroy_queue();
    // The video tick can retain the parent until the end of the current frame.
    for (unsigned i = 0; i < 100 && live; ++i) {
        os_sleep_ms(10);
        obs_wait_for_destroy_queue();
    }
    check(!live, "closed during inference");
}
