// SPDX-License-Identifier: GPL-2.0-or-later
// The sound against the picture, measured where OBS hands both to an encoder: a camera flashes and a microphone
// beeps at the same moments, while a slow tracker makes the filter hold the camera back. The other channel is a
// steady tone, where any click shows.
#pragma once
#include "async.h"
#include <algorithm>
#include <chrono>
#include <media-io/audio-io.h>
#include <media-io/video-io.h>
#include <thread>
#include <vector>

namespace in_step
{
constexpr unsigned hz = 48000;
constexpr uint64_t frame_ns = 1000000000 / 30, second = 1000000000;
static std::mutex guard;
static std::vector<uint64_t> flashes, beeps;
static double roughest;
static std::atomic<bool> going{true};

static void seen(void *, video_data *frame)
{
    static bool lit;
    // Away from where a look is drawn.
    const bool now_lit = frame->data[0][0] > 128;
    if (now_lit && !lit) {
        std::lock_guard hold(guard);
        flashes.push_back(frame->timestamp);
    }
    lit = now_lit;
}
static void heard(void *, size_t, audio_data *audio)
{
    static float a, b;
    static uint64_t quiet;
    auto tone = reinterpret_cast<const float *>(audio->data[0]), beep = reinterpret_cast<const float *>(audio->data[1]);
    std::lock_guard hold(guard);
    for (unsigned i = 0; i < audio->frames; ++i) {
        // A steady tone bends little from one sample to the next. A click bends it sharply.
        roughest = std::max(roughest, std::abs(double(tone[i]) - 2. * b + a));
        a = b;
        b = tone[i];
        auto at = audio->timestamp + uint64_t(i) * second / hz;
        if (std::abs(beep[i]) > .1f) {
            if (at - quiet > second / 4)
                beeps.push_back(at);
            quiet = at;
        }
    }
}

// One OBS period at 30 fps is 33333333 ns. At 48 kHz that must delay an
// impulse by 1600 samples, even when it crosses an audio block boundary.
static void check_samples()
{
    constexpr unsigned block = 1024;
    face::Line line;
    line.make();
    obs_audio_data packet{};
    packet.frames = block;
    float left[block], right[block];
    packet.data[0] = reinterpret_cast<uint8_t *>(left);
    packet.data[1] = reinterpret_cast<uint8_t *>(right);
    for (unsigned frames : {1u, 2u, 0u}) {
        line.want = frames * frame_ns;
        for (unsigned i = 0; i < 10; ++i) {
            std::fill_n(left, block, 0.f);
            std::fill_n(right, block, 0.f);
            if (i == 4) {
                left[block - 1] = 1;
                right[block - 1] = -1;
            }
            line.pass(&packet);
            for (unsigned j = 0; j < block; ++j) {
                const bool pulse = i * block + j == 5 * block - 1 + frames * (hz / 30);
                check(left[j] == (pulse ? 1.f : 0.f) && right[j] == -left[j], "exact delay on both channels");
            }
        }
    }
}

// What came in while nothing waited is there when something does: the first pulse ends a quiet time.
static void check_past()
{
    constexpr unsigned block = 1024;
    face::Line line;
    line.make();
    obs_audio_data packet{};
    packet.frames = block;
    float mono[block];
    packet.data[0] = reinterpret_cast<uint8_t *>(mono);
    for (unsigned i = 0; i < 60; ++i) {
        std::fill_n(mono, block, 0.f);
        mono[block - 1] = i == 40;
        line.want = i > 40 ? frame_ns : 0;
        line.pass(&packet);
        for (unsigned j = 0; j < block; ++j) {
            const unsigned at = i * block + j, pulse = 41 * block - 1;
            check(mono[j] == (at == pulse || at == pulse + hz / 30 ? 1.f : 0.f), "the sound before a delay");
        }
    }
}

// Both from one clock, as a camera and a microphone are.
static void play(obs_source_t *mic)
{
    std::vector<uint32_t> dark(size_t(w) * h, 0xff202020), light(size_t(w) * h, 0xffffffff);
    const auto from = os_gettime_ns();
    for (uint64_t i = 0; going; ++i) {
        const auto at = from + i * frame_ns;
        if (auto now = os_gettime_ns(); at > now)
            std::this_thread::sleep_for(std::chrono::nanoseconds(at - now));
        deliver(camera, w, h, (i % 30 ? dark : light).data(), at);
        constexpr unsigned n = hz / 30;
        float left[n], right[n];
        for (unsigned k = 0; k < n; ++k) {
            left[k] = .3f * float(std::sin(6.283185307 * 200 * double((i * n + k) % hz) / hz));
            right[k] = i % 30 || k > hz / 100 ? 0 : .5f * std::sin(6.2831853f * 1000 * float(k) / hz + 1.5707963f);
        }
        obs_source_audio sound{};
        sound.data[0] = reinterpret_cast<uint8_t *>(left);
        sound.data[1] = reinterpret_cast<uint8_t *>(right);
        sound.frames = n;
        sound.speakers = SPEAKERS_STEREO;
        sound.format = AUDIO_FORMAT_FLOAT_PLANAR;
        sound.samples_per_sec = hz;
        sound.timestamp = at;
        obs_source_output_audio(mic, &sound);
    }
}

// How far the sound is behind the picture, in ms, and the sharpest bend of the tone, over some seconds.
static double measure(const char *what, unsigned seconds)
{
    os_sleep_ms(1500);
    {
        std::lock_guard hold(guard);
        flashes.clear();
        beeps.clear();
    }
    os_sleep_ms(seconds * 1000 + 300);
    std::lock_guard hold(guard);
    std::vector<double> all;
    for (auto flash : flashes)
        for (auto beep : beeps)
            if (auto off = (double(beep) - double(flash)) / 1e6; std::abs(off) < 400)
                all.push_back(off);
    check(all.size() + 2 >= seconds, "a flash and a beep every second");
    std::sort(all.begin(), all.end());
    // The usual one: a single picture that a busy computer drew late says nothing.
    const double usual = all[all.size() / 2];
    auto f = filter();
    printf("%-34s camera held back %3u ms, sound %+6.1f ms from the picture (%+.1f to %+.1f), sharpest bend %.4f\n", what,
           f ? f->told.delayMs.load() : 0u, usual, all.front(), all.back(), roughest);
    fflush(stdout);
    // From the change that came before. The tone itself bends by 0.0002.
    // Without our filter a click is OBS's own, when it makes more room for late sound.
    check(!f || roughest < .001, "no click");
    roughest = 0;
    return usual;
}

static int test(bool dynamic)
{
    w = 320;
    h = 240;
    face::factory = []() -> std::unique_ptr<face::Tracker> { return std::make_unique<Script>(); };
    Isolated obs(30, w, h);
    // Keep the mixer latency fixed throughout the comparison. Dynamic
    // buffering can insert a 1024-sample block between two measurements.
    obs_audio_info2 sound{hz, SPEAKERS_STEREO, dynamic ? 960u : 100u, !dynamic};
    check(obs_reset_audio2(&sound), "sound");
    check_samples();
    check_past();
    open(nullptr, true);
    obs_source_info info{};
    info.id = "test_microphone";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_AUDIO;
    info.get_name = [](void *) { return "Synthetic sound"; };
    info.create = [](obs_data_t *, obs_source_t *s) -> void * { return s; };
    info.destroy = [](void *) {};
    obs_register_source(&info);
    auto mic = obs_source_create(info.id, "Mic", nullptr, nullptr);
    obs_set_output_source(0, camera);
    obs_set_output_source(1, mic);
    obs_add_raw_video_callback(nullptr, seen, nullptr);
    obs_add_raw_audio_callback(0, nullptr, heard, nullptr);
    std::thread player(play, mic);
    os_sleep_ms(3000); // Let both streams start before measuring.
    {
        std::lock_guard hold(guard);
        roughest = 0;
    }
    const auto before = measure("without a filter", 4);
    auto mine = std::string(R"("micUuid":")") + obs_source_get_uuid(mic) + '"';
    auto same = [&](double off, const char *what) { check(std::abs(off - before) < 5, what); };
    check(says(ask(R"({"op":"set","maxDelayMs":50,"layers":[{"look":"crown"}],)" + mine + "}"), "\"ready\""), "a look and the microphone");
    same(measure("a look, answered in time", 4), "in step with a look");
    slow = 45;
    same(measure("a slow tracker, one picture", 5), "in step one picture later");
    check(filter()->told.delayMs == 33, "one picture later");
    ask(R"({"op":"add","layers":[],"maxDelayMs":70})");
    slow = 60;
    same(measure("slower, two pictures", 5), "in step two pictures later");
    check(filter()->told.delayMs == 67, "two pictures later");
    ask(R"({"op":"off"})");
    same(measure("the look taken off", 4), "in step after a look");
    check(!obs_source_filter_count(mic) && !obs_source_get_sync_offset(mic), "nothing stays on the microphone");
    // Taken off at any moment of OBS's drawing, also while it waits for the tracker.
    slow = 12;
    for (unsigned i = 0; i < 100; ++i) {
        ask(R"({"op":"set","quality":"glued","layers":[{"look":"crown"}]})");
        os_sleep_ms(50 + i * 7 % 33);
        ask(R"({"op":"off"})");
    }
    going = false;
    player.join();
    obs_remove_raw_audio_callback(0, heard, nullptr);
    obs_remove_raw_video_callback(seen, nullptr);
    obs_set_output_source(0, nullptr);
    obs_set_output_source(1, nullptr);
    obs_source_release(mic);
    close();
    return 0;
}
} // namespace in_step
