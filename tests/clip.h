// SPDX-License-Identifier: GPL-2.0-or-later
// A recorded clip fed in as a webcam gives it, at its own pace, through the real filter. Every picture OBS shows is
// compared with where the face is in that very picture, found beforehand with all the time in the world.
// The clip stays where it is: nothing of it is kept but what OUT is asked for.
#pragma once
#include "async.h"
#ifdef _WIN32
#define popen _popen
#define pclose _pclose
#endif

namespace clip
{
#ifdef _WIN32
constexpr char READ[] = "rb", WRITE[] = "wb";
#else
constexpr char READ[] = "r", WRITE[] = "w";
#endif
constexpr unsigned held[] = {1, 33, 263, 61, 291, 199, 10, 152, 234, 454};
struct Known {
    unsigned serial = 0;
    std::array<Point, face::points> at{};
};
struct Drawn {
    unsigned picture = 0, delay = 0, back = 0;
    bool any = false, own = false;
    std::array<Point, std::size(held)> at{};
};
static std::vector<Known> truth;
static std::vector<Drawn> drawn;
static std::vector<std::vector<uint8_t>> pictures;
static face::Seen raw;
static uint64_t began, picked;
static std::atomic<bool> playing{false};
static double fps = 30;
// The private view of the window, when that is what is asked for: it is read as the window does.
static bool mirrored = false;
static std::atomic<uint64_t> given{0}, waited{0};
struct Tick {
    uint64_t at, picked;
};
static std::array<Tick, 16> ticks{};
static unsigned ticked = 0;

struct Heard : face::Tracker {
    std::unique_ptr<face::Tracker> real = face::cpu_tracker();
    face::Seen read(const face::Frame &frame) override
    {
        raw = real->read(frame);
        ++looks;
        return raw;
    }
};

static void load(const std::string &file, const char *format, unsigned bytes)
{
    pictures.clear();
    auto command = "ffmpeg -v error -i \"" + file + "\" -an -f rawvideo -pix_fmt " + format + " -s " + std::to_string(w) + "x" + std::to_string(h) + " -";
    auto pipe = popen(command.c_str(), READ);
    check(pipe, "ffmpeg");
    for (;;) {
        std::vector<uint8_t> one(bytes);
        if (fread(one.data(), 1, bytes, pipe) != bytes)
            break;
        pictures.push_back(std::move(one));
    }
    pclose(pipe);
    check(pictures.size() > 10, "a clip that ffmpeg can read");
}

// The drawn head, that turns and leans as fast as a person can: where it is, is known.
static bool synthetic = false;
static void draw_clip()
{
    synthetic = true;
    w = 640;
    h = 360;
    std::vector<fixture::Head> heads(180);
    for (unsigned i = 0; i < heads.size(); ++i) {
        const float t = float(i) / 30;
        auto &head = heads[i];
        head.yaw = .5f * std::sin(4 * t);
        head.roll = .15f * std::sin(3 * t);
        head.cx = .5f + .12f * std::sin(5 * t);
        head.cy = .55f;
        head.noise = .04f;
        head.seed = i + 1;
        Known one;
        one.serial = 1;
        one.at = head.truth(w, h).at;
        truth.push_back(one);
    }
    fixture::Film film(heads, w, h);
    for (unsigned i = 0; i < heads.size(); ++i) {
        auto pixels = film.at(i);
        auto from = reinterpret_cast<const uint8_t *>(pixels.data());
        pictures.emplace_back(from, from + pixels.size() * 4);
    }
}

// The same models, with several looks at each picture, so that the place they look at has settled.
static void learn(const std::string &file)
{
    scripted();
    face::on_card = false;
    face::factory = []() -> std::unique_ptr<face::Tracker> { return std::make_unique<Heard>(); };
    Isolated obs(30, w, h);
    open();
    obs_source_inc_showing(camera);
    load(file, "rgba", w * h * 4);
    std::vector<uint32_t> pixels(size_t(w) * h);
    check(says(put("shades"), "ready"), "a look");
    for (unsigned i = 0; i < pictures.size(); ++i) {
        memcpy(pixels.data(), pictures[i].data(), pictures[i].size());
        show(pixels);
        run(i ? 5 : 30);
        Known one;
        one.serial = raw.faces[0].serial;
        one.at = raw.faces[0].at;
        truth.push_back(one);
    }
    obs_source_dec_showing(camera);
    ask(R"({"op":"off"})");
    close();
}

static void note(face::Filter *f, uint64_t picked, float scale);
static std::array<std::atomic<uint64_t>, 16> drawn_at{};
static void render(void *, gs_effect_t *)
{
    obs_source_video_render(camera);
    ticks[++ticked % ticks.size()] = {obs_get_video_frame_time(), picked};
    if (!mirrored)
        note(filter(), picked, 1);
}
// After the mirror drew: what it shows was picked in the tick it says.
static void reflected(void *)
{
    static uint64_t last = 0;
    if (!face::mirror || face::mirror->asked == last)
        return;
    last = face::mirror->asked;
    drawn_at[(face::mirror->header().seq + face::mirror->pending) % 16] = obs_get_video_frame_time();
    auto &f = face::mirror->filter;
    check(!f.picture || f.picture - 1 == obs_get_video_frame_time(), "read in the same tick");
    for (auto &t : ticks)
        if (t.at == (f.picture ? f.shown_time - 1 - f.moved_by : obs_get_video_frame_time()))
            return note(&f, t.picked, float(w) / float(face::mirror->width));
}
static void note(face::Filter *f, uint64_t picked, float scale)
{
    if (!playing || !f || !picked || picked < began)
        return;
    Drawn d;
    unsigned now = unsigned(double(picked - began) * fps / 1e9 + .5);
    d.delay = f->told.delayMs;
    // The picture the filter says it shows, which may be an older one.
    const auto shown = mirrored ? 0 : f->picture + f->moved_by - f->shown_time;
    const auto back = unsigned(double(shown) * fps / 1e9 + .5);
    d.back = back;
    if (now < back || now - back >= truth.size())
        return;
    d.picture = now - back;
    d.any = f->shown[0].serial != 0;
    d.own = f->about(f->shown_time) != nullptr;
    for (unsigned k = 0; k < std::size(held); ++k)
        d.at[k] = f->shown[0].pose.at(f->shown[0].on[held[k]]) * scale;
    drawn.push_back(d);
}

static int play(const std::string &file, const std::string &set, const char *out, const char *csv)
{
    if (!synthetic)
        load(file, "yuv420p", w * h * 3 / 2);
    Isolated obs(30, w, h);
    open(nullptr, true);
    obs_source_info tap{};
    tap.id = "clip_tap";
    tap.type = OBS_SOURCE_TYPE_FILTER;
    tap.output_flags = OBS_SOURCE_ASYNC_VIDEO;
    tap.get_name = [](void *) { return "Tap"; };
    tap.create = [](obs_data_t *, obs_source_t *s) -> void * { return s; };
    tap.destroy = [](void *) {};
    tap.filter_video = [](void *, obs_source_frame *frame) {
        picked = frame->timestamp;
        return frame;
    };
    obs_register_source(&tap);
    auto marker = obs_source_create_private(tap.id, "Tap", nullptr);
    obs_source_filter_add(camera, marker);
    obs_source_release(marker);
    obs_source_info info{};
    info.id = "clip";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
    info.get_name = [](void *) { return "Clip"; };
    info.create = [](obs_data_t *, obs_source_t *s) -> void * { return s; };
    info.destroy = [](void *) {};
    info.get_width = [](void *) { return w; };
    info.get_height = [](void *) { return h; };
    info.video_render = render;
    obs_register_source(&info);
    auto outer = obs_source_create(info.id, "Clip", nullptr, nullptr);
    obs_source_inc_showing(camera);
    obs_set_output_source(0, outer);
    mirrored = says(set, "try_on");
    // OBS calls the last one added first: this one runs once the view was drawn.
    if (mirrored)
        obs_add_main_rendered_callback(reflected, nullptr);
    std::string opened;
    for (int i = 0; i < 100 && !says(opened, "ready"); ++i) {
        opened = ask(set);
        os_sleep_ms(mirrored ? 20 : 0); // A camera that has no picture yet can't be tried on.
        if (i == 20 || !mirrored)
            break;
    }
    if (!mirrored)
        check(says(opened, "ready"), "what to draw");

    std::atomic<bool> stop{false};
    // The window: looks every `poll` ms, and asks for the next picture once it has one.
    std::thread window([&] {
        if (!mirrored)
            return;
        const unsigned poll = std::getenv("STREAMERZ_TEST_POLL") ? unsigned(atoi(std::getenv("STREAMERZ_TEST_POLL"))) : 16;
        while (!stop && !says(ask(set), "ready"))
            os_sleep_ms(20);
        for (uint64_t seen = 0; !stop; os_sleep_ms(poll)) {
            std::lock_guard guard(face::mirror_lock);
            if (!face::mirror)
                continue;
            auto &head = face::mirror->header();
            auto seq = head.seq.load();
            if (seq == seen && seen)
                continue;
            if (playing && seq != seen) {
                ++given;
                const auto now = os_gettime_ns();
                os_sleep_ms(1); // It may have been given a moment before its time was noted.
                waited += now - drawn_at[seq % 16];
            }
            seen = seq;
            ++head.want;
        }
        obs_remove_main_rendered_callback(reflected, nullptr);
    });
    // Its first picture for two seconds, then the clip, once. A webcam's pictures come some ms after they were taken.
    const unsigned still = unsigned(2 * fps);
    began = os_gettime_ns() + uint64_t(still * 1e9 / fps);
    std::thread feeding([&] {
        for (unsigned i = 0; i < still + pictures.size() && !stop; ++i) {
            auto at = began - uint64_t(still * 1e9 / fps) + uint64_t(i * 1e9 / fps);
            os_sleepto_ns(at + 4000000 + (i * 7 % 13) * 500000);
            auto &p = pictures[i < still ? 0 : i - still];
            if (synthetic) {
                deliver(camera, w, h, reinterpret_cast<uint32_t *>(p.data()), at);
                continue;
            }
            obs_source_frame frame{};
            frame.data[0] = p.data();
            frame.data[1] = p.data() + w * h;
            frame.data[2] = p.data() + w * h * 5 / 4;
            frame.linesize[0] = w;
            frame.linesize[1] = frame.linesize[2] = w / 2;
            frame.width = w;
            frame.height = h;
            frame.format = VIDEO_FORMAT_I420;
            frame.timestamp = at;
            video_format_get_parameters_for_format(VIDEO_CS_709, VIDEO_RANGE_PARTIAL, VIDEO_FORMAT_I420, frame.color_matrix,
                                                   frame.color_range_min, frame.color_range_max);
            obs_source_output_video(camera, &frame);
        }
    });
    static FILE *film = nullptr;
    auto keep = [](void *, video_data *frame) {
        if (mirrored) {
            // What the window has at this moment, for as long as it has it.
            std::lock_guard guard(face::mirror_lock);
            static std::vector<uint8_t> last(size_t(640) * 360 * 4);
            if (face::mirror && face::mirror->memory.data && face::mirror->header().seq)
                memcpy(last.data(), face::mirror->memory.data + 64 + (face::mirror->header().seq % 2) * last.size(), last.size());
            fwrite(last.data(), 1, last.size(), film);
            return;
        }
        for (unsigned y = 0; y < h; ++y)
            fwrite(frame->data[0] + size_t(y) * frame->linesize[0], 1, w * 4, film);
    };
    os_sleepto_ns(began);
    check(!out || !mirrored || h * 16 == w * 9, "a wide clip");
    if (out) {
        auto command = "ffmpeg -v error -y -f rawvideo -pix_fmt bgra -s " + (mirrored ? "640x360" : std::to_string(w) + "x" + std::to_string(h)) +
                       " -r 30 -i - -c:v libx264 -preset ultrafast -crf 16 -pix_fmt yuv420p \"" + out + "\"";
        film = popen(command.c_str(), WRITE);
        obs_add_raw_video_callback(nullptr, keep, nullptr);
    }
    playing = true;
    auto cpu = cpu_seconds();
    auto late = obs_get_lagged_frames();
    feeding.join();
    os_sleep_ms(200);
    playing = false;
    cpu = cpu_seconds() - cpu;
    auto status = ask(R"({"op":"status"})");
    late = obs_get_lagged_frames() - late;
    stop = true;
    window.join();
    if (out) {
        obs_remove_raw_video_callback(keep, nullptr);
        pclose(film);
    }
    obs_set_output_source(0, nullptr);
    obs_source_dec_showing(camera);
    obs_source_release(outer);
    obs_wait_for_destroy_queue();

    if (mirrored)
        printf("the window's view: %.1f pictures a second, each %.0f ms after its turn in OBS\n", double(given) * fps / double(pictures.size()),
               given ? double(waited) / double(given) * 1e-6 : 0);
    auto number = [&](const char *key) {
        auto at = status.find(key);
        return at == std::string::npos ? 0 : atoi(status.c_str() + at + strlen(key) + 1);
    };
    // Along the movement: what is behind it. Beside it: what is only another place.
    std::ofstream table;
    if (csv)
        table.open(csv);
    double lagTop = 0, lagLow = 0;
    unsigned stayed = 0, lost = 0, others = 0, delay = 0;
    std::vector<double> off, fast;
    std::vector<bool> seen(truth.size());
    for (auto &d : drawn) {
        auto i = d.picture;
        stayed += seen[i];
        seen[i] = true;
        delay = std::max(delay, d.delay);
        if (!truth[i].serial)
            continue;
        if (!d.any) {
            ++lost;
            continue;
        }
        others += !d.own;
        double sum = 0, speed = 0, along = 0;
        for (unsigned k = 0; k < std::size(held); ++k) {
            auto e = truth[i].at[held[k]] - d.at[k];
            sum += std::hypot(e.x, e.y) / std::size(held);
            if (i && i + 1 < truth.size() && truth[i - 1].serial && truth[i + 1].serial) {
                auto v = (truth[i + 1].at[held[k]] - truth[i - 1].at[held[k]]) * float(fps / 2);
                lagTop += e.x * v.x + e.y * v.y;
                lagLow += v.x * v.x + v.y * v.y;
                speed += std::hypot(v.x, v.y) / std::size(held);
                along += (e.x * v.x + e.y * v.y) / std::max(1.f, std::hypot(v.x, v.y)) / std::size(held);
            }
        }
        off.push_back(sum);
        if (speed > 200)
            fast.push_back(sum);
        if (csv)
            table << i << "," << d.own << "," << d.delay << "," << sum << "," << along << "," << speed << "\n";
    }
    std::sort(off.begin(), off.end());
    std::sort(fast.begin(), fast.end());
    auto part = [](std::vector<double> &v, double at) { return v.empty() ? 0 : v[size_t(double(v.size() - 1) * at)]; };
    printf("%s\n  %zu drawn, %u never shown, %u twice, %u with no face, %u not from their own picture, %u late, held back %u ms\n", set.c_str(), drawn.size(),
           unsigned(std::count(seen.begin(), seen.end(), false)), stayed, lost, others, late, delay);
    printf("  off: middle %.2f px, 95%% %.2f, worst %.2f; moving fast (%zu): middle %.2f, 95%% %.2f, worst %.2f; behind %.1f ms\n", part(off, .5),
           part(off, .95), part(off, 1), fast.size(), part(fast, .5), part(fast, .95), part(fast, 1), lagLow > 0 ? 1000 * lagTop / lagLow : 0);
    printf("  %d looks a second, %.1f ms each, processor %.1f s in %.1f\n", number("rate\""), number("workerUs\"") / 1000., cpu, pictures.size() / fps);
    close();
    if (synthetic) {
        check(drawn.size() > truth.size() / 2 && lost * 10 < drawn.size(), "it is followed");
        // Automatic on a slow processor looks at fewer pictures than the camera gives. Nothing else may.
        const bool fewer = set.find("\"quality\"") == std::string::npos && set.find("try_on") == std::string::npos && number("rate\"") < int(fps);
        if (fewer)
            printf("  automatic looks less often here: this computer has no time for each picture\n");
        check(fewer || others * 20 <= drawn.size(), "every picture has the look where the face is in it");
        check(!mirrored || given * 3 > pictures.size() * 2, "the window's view goes on");
        check(lagLow > 0 && std::abs(lagTop / lagLow) < .008, "and not where it was before");
    }
    return 0;
}

// clip drawn SET                       the drawn head: fails when a look isn't where the head is
// clip FILE TRUTH                      finds the face in every picture
// clip FILE TRUTH SET [OUT] [CSV]      plays it: SET is the request, OUT a film of what OBS shows
static int test(int argc, char **argv)
{
    check(argc >= 2, "clip FILE TRUTH [SET [OUT [CSV]]], or clip drawn SET");
    if (!strcmp(argv[0], "drawn")) {
        draw_clip();
        return play(argv[0], argv[1], nullptr, nullptr);
    }
    if (argc == 2) {
        learn(argv[0]);
        std::ofstream file(argv[1], std::ios::binary);
        file.write(reinterpret_cast<const char *>(truth.data()), std::streamsize(truth.size() * sizeof(Known)));
        printf("%zu pictures, a face in %zu\n", truth.size(),
               size_t(std::count_if(truth.begin(), truth.end(), [](auto &k) { return k.serial != 0; })));
        return 0;
    }
    std::ifstream file(argv[1], std::ios::binary);
    for (Known one; file.read(reinterpret_cast<char *>(&one), sizeof one);)
        truth.push_back(one);
    check(!truth.empty(), "where the face is (clip FILE TRUTH)");
    return play(argv[0], argv[2], argc > 3 && *argv[3] ? argv[3] : nullptr, argc > 4 ? argv[4] : nullptr);
}
} // namespace clip
