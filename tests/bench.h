// SPDX-License-Identifier: GPL-2.0-or-later
// What the filter costs, drawn by OBS's own loop with the real tracker on a moving drawn head; and a film of it.
#pragma once

namespace bench_
{
static fixture::Head head;
static std::vector<uint32_t> pixels;
static std::unique_ptr<Timing> timing;
static unsigned drawn, wrong;
static std::atomic<bool> measuring{false};
static double lagTop, lagLow, missed, worst, first;
static uint64_t started, shownAt;
static bool found;

struct Move {
    float x, y, turn, vx, vy;
};
static Move move(uint64_t at)
{
    // As a person who talks: to the sides, up and down, and a tilt.
    float t = float(at - started) * 1e-9f, W = float(w), H = float(h);
    return {.05f * W * std::sin(3.1f * t), .03f * H * std::sin(4.3f * t), .14f * std::sin(2.3f * t),
            .05f * W * 3.1f * std::cos(3.1f * t), .03f * H * 4.3f * std::cos(4.3f * t)};
}
static uint64_t frame_time;
static void camera_render(void *, gs_effect_t *)
{
    auto m = move(frame_time);
    float cx = head.cx * float(w), cy = head.cy * float(h);
    gs_matrix_push();
    gs_matrix_translate3f(cx + m.x, cy + m.y, 0);
    gs_matrix_rotaa4f(0, 0, 1, m.turn);
    gs_matrix_translate3f(-cx, -cy, 0);
    face::sprite(picture, w, h);
    gs_matrix_pop();
}
// Between OBS and the camera, to time all that the camera draws.
static void outer_render(void *, gs_effect_t *)
{
    frame_time = os_gettime_ns();
    const bool sample = measuring && timing && drawn % 8 == 0;
    if (measuring && timing && drawn % 8 == 6)
        timing->read();
    if (sample)
        timing->begin();
    obs_source_video_render(camera);
    if (sample)
        timing->end();
    ++drawn;
    auto f = filter();
    if (!f || !f->shown[0].serial)
        return;
    if (!found) {
        found = true;
        first = double(frame_time - shownAt) * 1e-6;
    }
    if (!measuring)
        return;
    // How far the drawing is from the head in this very picture, and how much of that lies along its movement.
    auto m = move(frame_time);
    static const auto truth = head.truth(w, h);
    float cx = head.cx * float(w), cy = head.cy * float(h), c = std::cos(m.turn), s = std::sin(m.turn);
    for (unsigned i : {1u, 33u, 263u, 61u, 291u, 199u}) {
        float x = truth.at[i].x - cx, y = truth.at[i].y - cy;
        float dx = x * c - y * s + cx + m.x, dy = x * s + y * c + cy + m.y;
        auto p = f->shown[0].pose.at(f->shown[0].on[i]);
        double ex = dx - p.x, ey = dy - p.y, off = std::hypot(ex, ey);
        lagTop += ex * m.vx + ey * m.vy;
        lagLow += m.vx * m.vx + m.vy * m.vy;
        missed += off;
        worst = std::max(worst, off);
        ++wrong;
    }
}

#ifndef _WIN32
// The graphics time and memory the kernel counts for this program (drm fdinfo).
static void drm(double &ms, double &mib)
{
    ms = mib = 0;
    std::set<std::string> seen;
    auto dir = opendir("/proc/self/fdinfo");
    while (auto e = readdir(dir)) {
        std::ifstream file(std::string("/proc/self/fdinfo/") + e->d_name);
        std::string line, client;
        double time = 0, memory = 0;
        while (std::getline(file, line)) {
            std::istringstream in(line);
            std::string key;
            double value = 0;
            in >> key;
            if (key == "drm-client-id:")
                in >> client;
            else if (key == "drm-engine-render:")
                in >> value, time = value * 1e-6;
            else if (key.rfind("drm-resident-", 0) == 0)
                in >> value, memory += value / 1024;
        }
        if (!client.empty() && seen.insert(client).second) {
            ms += time;
            mib += memory;
        }
    }
    closedir(dir);
}
#else
static void drm(double &ms, double &mib) { ms = mib = 0; }
#endif

static void measure(const char *name, double seconds, unsigned fps)
{
    obs_enter_graphics();
    timing = std::make_unique<Timing>();
    drawn = wrong = 0;
    lagTop = lagLow = missed = worst = 0;
    measuring = true;
    obs_leave_graphics();
    double ms0, ms1, mib;
    drm(ms0, mib);
    auto cpu = cpu_seconds();
    auto start = os_gettime_ns();
    auto lagged = obs_get_lagged_frames();
    auto total = obs_get_total_frames();
    os_sleep_ms(uint32_t(seconds * 1000));
    double real = double(os_gettime_ns() - start) * 1e-9;
    cpu = cpu_seconds() - cpu;
    drm(ms1, mib);
    total = obs_get_total_frames() - total;
    lagged = obs_get_lagged_frames() - lagged;
    auto status = ask(R"({"op":"status"})");
    obs_enter_graphics();
    measuring = false;
    double gpu = timing->n ? timing->total / timing->n : 0;
    timing.reset();
    double lag = lagLow > 0 ? lagTop / lagLow * 1000 : 0, off = wrong ? missed / wrong : 0, most = worst;
    obs_leave_graphics();
    auto number = [&](const char *key) {
        auto at = status.find(key);
        return at == std::string::npos ? 0 : atoi(status.c_str() + at + strlen(key) + 1);
    };
    printf("%-26s cpu %5.2f%% of all | graphics %6.3f ms a picture%s", name, cpu * 100 / real / std::max(1u, std::thread::hardware_concurrency()), gpu,
           "");
    if (ms1 > 0)
        printf(" (kernel %6.3f)", (ms1 - ms0) / std::max(1u, total));
    printf(" | OBS thread %5.3f of %.1f ms | late %u of %u | memory %.0f + %.0f MiB", double(obs_get_average_frame_time_ns()) * 1e-6, 1000. / fps,
           lagged, total, resident(), mib);
    if (wrong)
        printf(" | %u looks/s, %.1f ms each | %.1f px off, worst %.1f, behind %.0f ms", number("rate\""), number("workerUs\"") / 1000., off, most, lag);
    puts("");
    fflush(stdout);
}
} // namespace bench_

// bench [WIDTH HEIGHT FPS SECONDS [LOOKS]...]: LOOKS as crown,natural
static int bench(int count, char **args)
{
    using namespace bench_;
    unsigned fps = 30;
    double seconds = 8;
    if (count >= 2)
        w = unsigned(atoi(args[0])), h = unsigned(atoi(args[1]));
    if (count >= 3)
        fps = unsigned(atoi(args[2]));
    if (count >= 4)
        seconds = atof(args[3]);
    check(w >= 64 && h >= 64 && w <= 4096 && h <= 4096 && fps && seconds > 0, "bench WIDTH HEIGHT FPS SECONDS LOOKS");
    std::vector<std::string> sets(args + std::min(count, 4), args + count);
    if (sets.empty())
        sets = {"noir", "natural", "shades", "crown,natural,love"};
    Isolated obs(fps, w, h);
    head.cy = .56f;
    pixels = head.pixels(w, h);
    open(camera_render);
    show(pixels);
    obs_enter_graphics();
#ifdef _WIN32
    printf("%ux%u at %u, %s, %u threads\n", w, h, fps, gs_get_device_name(), std::thread::hardware_concurrency());
#else
    printf("%ux%u at %u, %s, %u threads\n", w, h, fps, reinterpret_cast<const char *>(glGetString(GL_RENDERER)), std::thread::hardware_concurrency());
#endif
    obs_leave_graphics();
    obs_source_info info{};
    info.id = "outer";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
    info.get_name = [](void *) { return "Outer"; };
    info.create = [](obs_data_t *, obs_source_t *s) -> void * { return s; };
    info.destroy = [](void *) {};
    info.get_width = [](void *) { return w; };
    info.get_height = [](void *) { return h; };
    info.video_render = outer_render;
    obs_register_source(&info);
    started = os_gettime_ns();
    auto outer = obs_source_create(info.id, "Outer", nullptr, nullptr);
    obs_source_inc_showing(camera);
    obs_set_output_source(0, outer);
    os_sleep_ms(1500);
    measure("off", seconds, fps);
    bool drawnOn = true;
    for (auto &set : sets) {
        std::string json = R"({"op":"set","layers":[)";
        std::istringstream in(set);
        for (std::string id; std::getline(in, id, ',');) {
            auto item = obs_data_create();
            if (!id.empty() && id.front() == '@') {
                auto path = face::asset_name(std::filesystem::absolute(face::asset_path(id.substr(1))));
                obs_data_set_string(item, "design", path.c_str());
            } else {
                obs_data_set_string(item, "look", id.c_str());
            }
            json += obs_data_get_json(item);
            json += ',';
            obs_data_release(item);
        }
        json.back() = ']';
        found = false;
        shownAt = os_gettime_ns();
        check(says(ask(json + "}"), "\"ready\""), "a look of the gallery");
        os_sleep_ms(4000);
        measure(set.c_str(), seconds, fps);
        const bool follows = filter()->tracks();
        ask(R"({"op":"off"})");
        os_sleep_ms(300);
        if (found)
            printf("  found after %.0f ms\n", first);
        else if (follows)
            drawnOn = false;
    }
    measure("off again", std::min(3., seconds), fps);
    obs_set_output_source(0, nullptr);
    obs_source_dec_showing(camera);
    obs_source_release(outer);
    close();
    if (!drawnOn)
        fprintf(stderr, "The head was not found.\n");
    return drawnOn ? 0 : 1;
}

// Every look on a moving head, as the real tracker sees it, for ffmpeg.
struct Counted : face::Tracker {
    std::unique_ptr<face::Tracker> real = face::cpu_tracker();
    face::Seen read(const face::Frame &frame) override
    {
        auto seen = real->read(frame);
        ++looks;
        return seen;
    }
};
static void film(const char *path, unsigned part, unsigned parts)
{
    scripted();
    face::factory = []() -> std::unique_ptr<face::Tracker> { return std::make_unique<Counted>(); };
    open();
    obs_source_inc_showing(camera);
    std::ofstream file(path, std::ios::binary);
    constexpr unsigned each = 48;
    unsigned n = 0;
    auto &gallery = face::gallery();
    for (size_t k = gallery.size() * (part - 1) / parts; k < gallery.size() * part / parts; ++k) {
        auto &[id, text] = gallery[k];
        n = unsigned(k) * each;
        std::vector<fixture::Head> all;
        auto act = acting(text, false);
        for (unsigned i = 0; i < each; ++i, ++n) {
            auto a = act;
            float t = float(n) / 30, on = std::clamp((float(i) - 8) / 6, 0.f, 1.f);
            a.yaw = .5f * std::sin(1.9f * t);
            a.pitch = .12f * std::sin(1.3f * t);
            a.roll = .14f * std::sin(1.1f * t);
            a.cx = .5f + .06f * std::sin(.9f * t);
            a.scale = 17 + 1.5f * std::sin(.7f * t);
            for (auto v : {&a.open, &a.smile, &a.kiss, &a.left})
                *v *= on;
            all.push_back(a);
        }
        fixture::Film heads(all, w, h);
        for (unsigned i = 0; i < each; ++i) {
            show(heads.at(i));
            if (!i)
                put(id);
            run(1);
            auto pixels = frame();
            file.write(reinterpret_cast<const char *>(pixels.data()), std::streamsize(pixels.size() * 4));
            check(bool(file), "write the film");
        }
    }
    obs_source_dec_showing(camera);
}
