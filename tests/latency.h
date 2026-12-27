// SPDX-License-Identifier: GPL-2.0-or-later
// Replay the same head at both rates. Use real crops, fences and inference, with no recording or camera.
#pragma once
#include "async.h"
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
static unsigned input, sent, repeats, selected, prior[2], maxDelay;
static uint64_t start;

// The marker is read independently of the tracker, after OBS chooses the picture.
static void asynchronous()
{
    obs_source_info tap{};
    tap.id = "marker";
    tap.type = OBS_SOURCE_TYPE_FILTER;
    tap.output_flags = OBS_SOURCE_ASYNC_VIDEO;
    tap.get_name = [](void *) { return "Marker"; };
    tap.create = [](obs_data_t *, obs_source_t *s) -> void * { return s; };
    tap.destroy = [](void *) {};
    tap.filter_video = [](void *, obs_source_frame *frame) {
        selected = frame->data[0][0];
        return frame;
    };
    obs_register_source(&tap);
    auto marker = obs_source_create_private(tap.id, "Marker", nullptr);
    obs_source_filter_add(camera, marker);
    obs_source_release(marker);
    obs_source_set_async_unbuffered(camera, true);
}

static void feed()
{
    if (!start)
        start = os_gettime_ns() - 45000000;
    auto elapsed = uint64_t(current) * 1000000000 / fps;
    for (;;) {
        uint64_t at = uint64_t(sent) * 1000000000 / input;
        // An older picture, irregular delivery and an occasional burst.
        auto jitter = sent % 19 == 6 ? 38000000 : (sent * 7 % 13) * 1000000;
        if (at + jitter > elapsed + 6000000)
            break;
        auto &sample = samples[sent++ % samples.size()];
        deliver(camera, w, h, sample.rgba.data(), start + at);
    }
}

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
    if (input) {
        feed();
        i = selected;
        repeats += i == prior[1];
    }
    auto f = filter();
    if (f) {
        unsigned delay = f->told.delayMs;
        maxDelay = std::max(maxDelay, delay);
        unsigned displayed = delay ? prior[delay > 1500 / fps ? 0 : 1] : i;
        prior[0] = prior[1];
        prior[1] = i;
        // Of a camera's pictures the filter says which one it shows: it may let the last one stay.
        if (!input)
            i = displayed;
        else if (f->shown_time)
            i = unsigned(double(f->shown_time - 1 - f->moved_by - start) * input / 1e9 + .5) % samples.size();
    }
    if (!f || !f->shown[0].serial) {
        missed += current > fps;
        return;
    }

    auto &shown = f->shown[0];
    if (current <= fps)
        return;
    ++measured;
    updates += previous != f->result().time;
    previous = f->result().time;
    Point nose = shown.pose.at(shown.on[1]);
    unsigned hz = input ? input : fps;
    if (i < hz / 2 && i > hz / 6) {
        ++stillFrames;
        shake += std::hypot(nose.x - last.x, nose.y - last.y);
    } else if (i > hz / 2 && i + 1 < samples.size()) {
        auto actual = samples[i].expected.at[1];
        auto v = (samples[i + 1].expected.at[1] - samples[i - 1].expected.at[1]) * (.5f * hz);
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

static int test(unsigned rate, const std::string &mode, unsigned cameraRate)
{
    check(rate == 30 || rate == 60, "latency 30|60 [mode]");
    fps = rate;
    input = cameraRate;
    unsigned hz = input ? input : fps;
    check(!input || (input >= 15 && input <= fps), "camera rate");
    w = input ? 640 : 960;
    h = input ? 480 : 540;
    samples.resize(2 * hz);
    std::vector<fixture::Head> heads;
    for (unsigned i = 0; i < samples.size(); ++i) {
        auto &a = samples[i];
        float t = std::max(0.f, float(i) / hz - .5f);
        a.head.yaw = .65f * std::sin(t * 4.18879f);
        a.head.noise = .04f;
        a.head.seed = 7 * i + 1;
        a.expected = a.head.truth(w, h);
        heads.push_back(a.head);
    }
    fixture::Film film(heads, w, h);
    for (unsigned i = 0; i < samples.size(); ++i)
        samples[i].rgba = film.at(i);
    if (input) {
        for (unsigned i = 0; i < samples.size(); ++i) {
            auto &pixels = samples[i].rgba;
            // Symmetric horizontal motion blur over the exposure.
            for (unsigned y = 0; y < h; ++y) {
                uint32_t left = pixels[y * w];
                for (unsigned x = 1; x + 1 < w; ++x) {
                    auto &pixel = pixels[y * w + x];
                    auto original = pixel;
                    pixel = ((left >> 2 & 0x3f3f3f3f) + (pixel >> 1 & 0x7f7f7f7f) +
                            (pixels[y * w + x + 1] >> 2 & 0x3f3f3f3f)) | 0xff000000;
                    left = original;
                }
            }
            pixels.front() = 0xff000000 | i;
        }
    }
    Isolated obs(fps, w, h);
    open(camera_draw, input != 0);
    if (input) {
        asynchronous();
        feed();
    } else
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
    os_sleep_ms(1000);
    auto late = obs_get_lagged_frames();
    os_sleep_ms(7500);
    late = obs_get_lagged_frames() - late;
    obs_set_output_source(0, nullptr);
    obs_source_dec_showing(camera);
    obs_source_release(outer);
    obs_wait_for_destroy_queue();
    obs_enter_graphics();
    check(measured > 5 * fps && speed > 0, "tracked the head");
    printf("camera %u, %u repeats, %u ms max delay, %u late, ", input, repeats, maxDelay, late);
    printf("latency %u fps %s: %.1f Hz, %.1f ms behind, %.2f px fast, %.2f px peak, %.2f px still, %u missed\n",
           fps, mode.c_str(), double(updates) * fps / measured, 1000 * along / speed, distance / movingFrames, peak,
           shake / stillFrames, missed);
    obs_leave_graphics();
    close();
    return 0;
}
} // namespace latency
