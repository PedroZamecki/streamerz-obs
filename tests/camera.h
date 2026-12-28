// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "async.h"
#include <chrono>
#include <thread>

namespace cameras
{
static void checks()
{
    constexpr uint64_t period = 33333333;
    using face::Pace;
    check(Pace::allowed(period, 50) == 1 && Pace::allowed(period, 33) == 1 && !Pace::allowed(period, 25) &&
              Pace::allowed(period, 70) == 2 && Pace::allowed(period, 200) == 3 && Pace::allowed(period / 2, 70) == 3,
          "as many pictures as fit in the longest delay");
    check(Pace::deadline(1000, 0, period) < period * 3 / 5 && Pace::deadline(period / 2, 0, period) == period * 3 / 5,
          "OBS keeps time for the rest of its picture");
    Pace p;
    for (int i = 0; i < 300; ++i) {
        check(p.waits() && !p.depth, "one late answer in three delays nothing");
        p.waited(i % 3, 2);
    }
    for (int i = 0; i < 6; ++i)
        p.waited(false, 2);
    check(p.depth == 1 && !p.late, "six late ones in a row hold the camera back by one picture");
    auto recover = [&] {
        unsigned pictures = 0;
        for (; p.depth || p.late; ++pictures) {
            check(pictures < 10000, "it comes back");
            if (p.waits())
                p.waited(true, 2);
        }
        return pictures;
    };
    auto first = recover();
    check(first >= 50 && first <= 70, "back to no delay two seconds after it fits again");
    for (int i = 0; i < 12; ++i)
        p.waited(false, 2);
    check(recover() >= 2 * first - 6, "and later the next time");
    p = {};
    for (int i = 0; i < 6; ++i)
        p.waited(false, 0);
    unsigned waits = 0;
    for (int i = 0; i < 150; ++i)
        if (p.waits()) {
            ++waits;
            p.waited(false, 0);
        }
    check(p.late && !p.depth && waits == 25, "never delayed: a computer that is too slow hardly waits");
    check(recover() <= 30, "and it is exact again within a second");
    p = {};
    for (int i = 0; i < 6; ++i)
        p.waited(false, 2);
    for (int i = 0; i < 6; ++i)
        p.held(false, 2);
    check(p.depth == 2 && !p.late, "two pictures only when one isn't enough");
    p = {};
    p.depth = 1;
    for (int i = 0; i < 400; ++i)
        p.held(i % 20 != 0, 2);
    check(p.depth == 1, "a late one now and then changes nothing");
    for (int i = 0; i < 400; ++i)
        p.held(i % 8 != 0, 2);
    check(p.depth == 2 && !p.late, "one late in eight is a camera that stutters: one picture more");
    for (int i = 0; i < 100; ++i)
        p.held(false, 2);
    check(p.depth == 2 && p.late, "no more than allowed, and then it is too slow");
    for (int i = 0; i < 12; ++i)
        p.held(true, 2);
    check(!p.late, "until most are in time again");

    constexpr uint64_t second = face::Watch::second;
    face::Watch watch;
    uint64_t at = 20 * second;
    // 15 a second on a canvas of 30, by a camera that counts from its start.
    for (unsigned i = 0; i <= 90; ++i)
        watch.sample(at + i * second / 30, 1 + (i / 2) * second / 15, 0);
    check(watch.known && watch.fps == 15 && !watch.age && !watch.late, "how fast a camera is");
    // OBS shows nothing new for 0.4 s, and stays that late.
    for (unsigned i = 91; i <= 180; ++i)
        watch.sample(at + i * second / 30, 1 + std::max(45u, (i - 12) / 2) * second / 15, 4);
    check(watch.age >= 395 && watch.age <= 405 && watch.slow >= 2, "how far behind it got");
    for (unsigned i = 0; i <= 90; ++i)
        watch.sample(at + 7 * second + i * second / 30, 1 + i * second / 30, 4);
    check(!watch.age && !watch.slow && watch.fps == 30, "a camera opened again");
    for (unsigned i = 91; i <= 150; ++i)
        watch.sample(at + 7 * second + i * second / 30, 1 + 3 * second, 9);
    check(!watch.fps && !watch.age, "a camera that stopped");
}

struct Input {
    obs_source_t *source = nullptr;
    uint64_t timestamp = 0, peak = 0, end = 0, first = 0, after = 0;
    unsigned count = 0;
};
static Input inputs[4];
static uint64_t start;
static unsigned ticks;
constexpr uint64_t scale = 10, interval = 1000000000 / (scale * 30);
static void draw(void *, gs_effect_t *)
{
    auto now = obs_get_video_frame_time();
    if (!start)
        start = now;
    auto n = (now - start) / interval;
    uint32_t blank[32 * 32]{};
    for (auto &in : inputs) {
        obs_source_video_render(in.source);
        if (in.timestamp && now >= in.timestamp) {
            auto age = (now - in.timestamp) * scale / 1000000;
            if (n < 290)
                in.first = age;
            in.peak = std::max(in.peak, age);
            if (n % 900 > 500 && n % 900 < 510)
                in.after = age;
            in.end = age;
        }
        // Every 30 virtual seconds a producer stalls for 400 ms and catches up.
        if (n % 900 < 300 || n % 900 >= 312)
            while (in.count <= n)
                deliver(in.source, 32, 32, blank, start + in.count++ * interval);
    }
    ++ticks;
}

static int soak()
{
    checks();
    Isolated obs(30 * scale, 32, 32);
    w = h = 32;
    open(nullptr, true);
    obs_source_info marker{};
    marker.id = "camera_age";
    marker.type = OBS_SOURCE_TYPE_FILTER;
    marker.output_flags = OBS_SOURCE_ASYNC_VIDEO;
    marker.get_name = [](void *) { return "Age"; };
    marker.create = [](obs_data_t *, obs_source_t *s) -> void * { return s; };
    marker.destroy = [](void *) {};
    marker.filter_video = [](void *data, obs_source_frame *frame) {
        auto parent = obs_filter_get_parent(static_cast<obs_source_t *>(data));
        for (auto &in : inputs)
            if (in.source == parent)
                in.timestamp = frame->timestamp;
        return frame;
    };
    obs_register_source(&marker);
    for (unsigned i = 0; i < 4; ++i) {
        auto &in = inputs[i];
        auto name = "Camera " + std::to_string(i);
        in.source = obs_source_create("v4l2_input", name.c_str(), nullptr, nullptr);
        obs_source_set_async_unbuffered(in.source, i & 1);
        auto tap = obs_source_create_private(marker.id, "Age", nullptr);
        obs_source_filter_add(in.source, tap);
        obs_source_release(tap);
        if (i >= 2) {
            auto request = obs_data_create_from_json(R"({"op":"set","layers":[{"look":"cat"}]})");
            auto reply = obs_data_create();
            obs_data_set_string(request, "source", name.c_str());
            face::request(request, reply, nullptr);
            check(!strcmp(obs_data_get_string(reply, "state"), "ready"), "filtered async source");
            obs_data_release(request);
            obs_data_release(reply);
        }
        obs_source_inc_showing(in.source);
    }
    obs_source_info outer{};
    outer.id = "all_cameras";
    outer.type = OBS_SOURCE_TYPE_INPUT;
    outer.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
    outer.get_name = [](void *) { return "All"; };
    outer.create = [](obs_data_t *, obs_source_t *s) -> void * { return s; };
    outer.destroy = [](void *) {};
    outer.get_width = outer.get_height = [](void *) { return 32u; };
    outer.video_render = draw;
    obs_register_source(&outer);
    auto source = obs_source_create(outer.id, "All", nullptr, nullptr);
    obs_set_output_source(0, source);
    os_sleep_ms(61500);
    obs_set_output_source(0, nullptr);
    obs_source_release(source);
    obs_wait_for_destroy_queue();
    obs_enter_graphics();
    for (unsigned i = 0; i < 4; ++i) {
        auto &in = inputs[i];
        printf("camera %u filtered %u unbuffered %u ticks %u simulated %.1f s age ms first %llu peak %llu after %llu end %llu\n",
               i, i >> 1, i & 1, ticks, in.count / 30., (unsigned long long)in.first, (unsigned long long)in.peak,
               (unsigned long long)in.after, (unsigned long long)in.end);
        check(in.count > 18000 && in.timestamp && in.first < 70, "ten minutes with hiccups");
        // What libobs does. The day it no longer does, catching up isn't needed.
        check(i & 1 ? in.end < 100 : in.end > 300, "a buffered camera stays behind");
        obs_source_dec_showing(in.source);
        obs_source_release(in.source);
    }
    obs_leave_graphics();
    close();
    return 0;
}

// One camera at its own speed, with buffering as OBS has it. It stalls for 0.4 seconds and then gives what it missed.
static std::atomic<unsigned> stall{0};
static std::atomic<bool> streaming{true};
static std::atomic<uint64_t> newest{0}, shown_now{0};
static void stream()
{
    std::vector<uint32_t> blank(32 * 32);
    const auto from = os_gettime_ns();
    for (uint64_t i = 1; streaming; ++i) {
        const auto at = i * interval * scale;
        if (stall.exchange(0))
            os_sleep_ms(400);
        if (auto now = os_gettime_ns() - from; at > now)
            std::this_thread::sleep_for(std::chrono::nanoseconds(at - now));
        newest = at;
        deliver(camera, 32, 32, blank.data(), at);
    }
}
static unsigned behind()
{
    // The most of a while: pictures come in between.
    uint64_t least = UINT64_MAX;
    for (int i = 0; i < 40; ++i, os_sleep_ms(10))
        least = std::min(least, newest - shown_now);
    return unsigned(least / 1000000);
}
static int hiccup()
{
    checks();
    w = h = 32;
    Isolated obs(30, w, h);
    open(nullptr, true);
    obs_source_info marker{};
    marker.id = "camera_age";
    marker.type = OBS_SOURCE_TYPE_FILTER;
    marker.output_flags = OBS_SOURCE_ASYNC_VIDEO;
    marker.get_name = [](void *) { return "Age"; };
    marker.create = [](obs_data_t *, obs_source_t *s) -> void * { return s; };
    marker.destroy = [](void *) {};
    marker.filter_video = [](void *, obs_source_frame *frame) {
        shown_now = frame->timestamp;
        return frame;
    };
    obs_register_source(&marker);
    auto tap = obs_source_create_private(marker.id, "Age", nullptr);
    obs_source_filter_add(camera, tap);
    obs_source_release(tap);
    obs_set_output_source(0, camera);
    // Attach to a camera already showing a picture. Until the next one arrives
    // the filter has no timestamp, even if OBS draws the old picture many times.
    uint32_t blank[32 * 32]{};
    deliver(camera, 32, 32, blank, 1);
    for (unsigned i = 0; i < 100 && !shown_now; ++i)
        os_sleep_ms(10);
    check(shown_now == 1, "a picture before the look");
    check(says(ask(R"({"op":"set","quality":"glued","layers":[{"look":"cat"}]})"), "ready"), "attach to a still camera");
    // Making the models takes a card a third of a second, or more.
    obs_enter_graphics();
    auto f = filter();
    for (unsigned i = 0; f && !f->asked_at && i < 100; ++i) {
        obs_leave_graphics();
        os_sleep_ms(50);
        obs_enter_graphics();
    }
    check(f && !f->picture && f->asked_at && !f->told.delayMs, "a look on the picture that is there, and no delay for it");
    obs_leave_graphics();
    ask(R"({"op":"off"})");
    std::thread producer(stream);
    auto told = [](const char *key) {
        auto data = obs_data_create_from_json(ask(R"({"op":"status"})").c_str());
        auto value = obs_data_get_int(data, key);
        obs_data_release(data);
        return unsigned(value);
    };
    os_sleep_ms(1500);
    check(behind() < 70, "in time");
    stall = 1;
    os_sleep_ms(2500);
    auto after = behind();
    printf("one hiccup of 400 ms: %u ms behind\n", after);
    obs_source_dec_showing(camera);
    obs_source_dec_active(camera);
    os_sleep_ms(500);
    obs_source_inc_showing(camera);
    obs_source_inc_active(camera);
    os_sleep_ms(1500);
    printf("hidden and shown again: %u ms behind\n", behind());
    check(after > 300 && behind() > 300, "OBS stays behind after a hiccup");

    ask(R"({"op":"catch_up"})");
    os_sleep_ms(400);
    auto dropped = told("caughtMs");
    after = behind();
    printf("caught up: %u ms behind, told %u ms\n", after, dropped);
    check(after < 70 && dropped > 300, "catch up");
    check(!obs_source_async_unbuffered(camera), "buffered as before");
    os_sleep_ms(4500);
    check(!filter(), "nothing stays on the camera");

    ask(R"({"op":"watch"})");
    os_sleep_ms(1500);
    stall = 1;
    os_sleep_ms(2200);
    printf("seen by the watch: %u pictures a second, %u ms behind\n", told("cameraFps"), told("ageMs"));
    check(told("cameraFps") >= 28 && told("cameraFps") <= 31 && told("ageMs") > 300, "a watch sees it");
    ask(R"({"op":"catch_up"})");
    os_sleep_ms(400);

    ask(R"({"op":"add","layers":[],"catchUp":true})");
    os_sleep_ms(1500);
    for (int i = 0; i < 2; ++i) {
        stall = 1;
        os_sleep_ms(5000);
        printf("by itself: %u ms behind\n", behind());
        check(behind() < 70 && filter(), "catches up by itself");
    }
    check(!obs_source_async_unbuffered(camera), "still buffered");
    // Taken off in the middle of it.
    ask(R"({"op":"catch_up"})");
    ask(R"({"op":"off"})");
    os_sleep_ms(200);
    check(!filter() && !obs_source_async_unbuffered(camera), "taken off, and buffered");
    streaming = false;
    producer.join();
    obs_set_output_source(0, nullptr);
    close();
    return 0;
}
} // namespace cameras
