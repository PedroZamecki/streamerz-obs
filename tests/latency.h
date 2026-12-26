// SPDX-License-Identifier: GPL-2.0-or-later
// Replay the same head at both rates. Use real crops, fences and inference, with no recording or camera.
#pragma once
namespace latency
{
struct Sample {
    fixture::Head head;
    std::vector<uint32_t> rgba;
    face::Face expected;
};
static std::vector<Sample> samples;
static unsigned fps, current, measured, missed, updates, stillFrames, movingFrames;
static uint64_t previous;
static double shake, distance, peak, along, speed;
static Point last;

static void camera_draw(void *, gs_effect_t *)
{
    auto &sample = samples[current % samples.size()];
    gs_texture_set_image(picture, reinterpret_cast<const uint8_t *>(sample.rgba.data()), w * 4, false);
    face::sprite(picture, w, h);
}

static void draw(void *, gs_effect_t *)
{
    obs_source_video_render(camera);
    unsigned i = current++ % samples.size();
    auto f = filter();
    if (!f || !f->shown[0].serial) {
        missed += current > fps;
        return;
    }
    if (f->told.delayMs)
        i = (i + samples.size() - 2) % samples.size();
    auto &shown = f->shown[0];
    if (current <= fps)
        return;
    ++measured;
    updates += previous != f->result.time;
    previous = f->result.time;
    Point nose = shown.pose.at(shown.on[1]);
    if (i < fps / 2 && i > fps / 6) {
        ++stillFrames;
        shake += std::hypot(nose.x - last.x, nose.y - last.y);
    } else if (i > fps / 2 && i + 1 < samples.size()) {
        auto actual = samples[i].expected.at[1];
        auto v = (samples[i + 1].expected.at[1] - samples[i - 1].expected.at[1]) * (.5f * fps);
        auto d = actual - nose;
        auto e = std::hypot(d.x, d.y);
        ++movingFrames;
        distance += e;
        peak = std::max(peak, double(e));
        along += d.x * v.x + d.y * v.y;
        speed += v.x * v.x + v.y * v.y;
    }
    last = nose;
}

static int test(unsigned rate, const std::string &mode)
{
    check(rate == 30 || rate == 60, "latency 30|60 [mode]");
    fps = rate;
    w = 960;
    h = 540;
    samples.resize(2 * fps);
    std::vector<fixture::Head> heads;
    for (unsigned i = 0; i < samples.size(); ++i) {
        auto &a = samples[i];
        float t = std::max(0.f, float(i) / fps - .5f);
        a.head.yaw = .65f * std::sin(t * 4.18879f);
        a.head.noise = .04f;
        a.head.seed = 7 * i + 1;
        a.expected = a.head.truth(w, h);
        heads.push_back(a.head);
    }
    fixture::Film film(heads, w, h);
    for (unsigned i = 0; i < samples.size(); ++i)
        samples[i].rgba = film.at(i);
    Isolated obs(fps, w, h);
    open(camera_draw);
    show(samples[0].rgba);
    check(says(ask("{\"op\":\"set\",\"quality\":\"" + mode + "\",\"layers\":[{\"look\":\"cat\"}]}"), "ready"), "quality");
    obs_source_info info{};
    info.id = "latency";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
    info.get_name = [](void *) { return "Latency"; };
    info.create = [](obs_data_t *, obs_source_t *s) -> void * { return s; };
    info.destroy = [](void *) {};
    info.get_width = [](void *) { return w; };
    info.get_height = [](void *) { return h; };
    info.video_render = draw;
    obs_register_source(&info);
    auto outer = obs_source_create(info.id, "Latency", nullptr, nullptr);
    obs_source_inc_showing(camera);
    obs_set_output_source(0, outer);
    os_sleep_ms(8500);
    obs_set_output_source(0, nullptr);
    obs_source_dec_showing(camera);
    obs_source_release(outer);
    obs_wait_for_destroy_queue();
    obs_enter_graphics();
    check(measured > 5 * fps && speed > 0, "tracked the head");
    printf("latency %u fps %s: %.1f Hz, %.1f ms behind, %.2f px fast, %.2f px peak, %.2f px still, %u missed\n",
           fps, mode.c_str(), double(updates) * fps / measured, 1000 * along / speed, distance / movingFrames, peak,
           shake / stillFrames, missed);
    obs_leave_graphics();
    close();
    return 0;
}
} // namespace latency
