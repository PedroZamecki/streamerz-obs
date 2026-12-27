// SPDX-License-Identifier: GPL-2.0-or-later
// A plugin for OBS with a camera that shows the drawn head, for tests in a whole OBS of their own: no device is ever
// opened. With STREAMERZ_TEST_CLIP it plays that file, round and round: raw pictures of 1280 by 720 in I420, 30 a second.
// In 8 seconds the head sways, smiles, goes away and comes back. With STREAMERZ_TEST_SPEAKS it is the one of speaker.h,
// at that many pictures a second, and there is a microphone and the sound of a game that beep with it.
// Built only with STREAMERZ_OBS_TEST.
#include "speaker.h"
#include "async.h"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <obs-module.h>
#include <util/platform.h>
#include <thread>

OBS_DECLARE_MODULE()

constexpr uint64_t second = 1000000000;
constexpr unsigned width = 1280, height = 720, rate = 15, count = 8 * rate;

struct Camera {
    std::atomic<bool> going{true};
    std::thread thread;
    void play(obs_source_t *source, const char *path)
    {
        std::ifstream file(path, std::ios::binary);
        std::vector<char> one(width * height * 3 / 2);
        const uint64_t from = os_gettime_ns();
        for (uint64_t i = 0; going; ++i) {
            if (!file.read(one.data(), std::streamsize(one.size()))) {
                file.clear();
                file.seekg(0);
                if (!file.read(one.data(), std::streamsize(one.size())))
                    return;
            }
            const uint64_t at = from + i * 1000000000 / 30;
            os_sleepto_ns(at + 4000000 + (i * 7 % 13) * 500000);
            obs_source_frame frame{};
            const auto data = reinterpret_cast<uint8_t *>(one.data());
            frame.data[0] = data;
            frame.data[1] = data + width * height;
            frame.data[2] = data + width * height * 5 / 4;
            frame.linesize[0] = width;
            frame.linesize[1] = frame.linesize[2] = width / 2;
            frame.width = width;
            frame.height = height;
            frame.format = VIDEO_FORMAT_I420;
            frame.timestamp = at;
            video_format_get_parameters_for_format(VIDEO_CS_709, VIDEO_RANGE_PARTIAL, VIDEO_FORMAT_I420, frame.color_matrix,
                                                   frame.color_range_min, frame.color_range_max);
            obs_source_output_video(source, &frame);
        }
    }
    void speak(obs_source_t *source, unsigned fps)
    {
        auto film = speaker::film(fps);
        const uint64_t from = os_gettime_ns() / second + 1;
        for (uint64_t i = 0; going; ++i) {
            // The time it was taken, and some milliseconds until it is here, never the same.
            const uint64_t at = from * second + i * second / fps;
            os_sleepto_ns(at + 9000000 + i * 7 % 13 * 500000);
            deliver(source, speaker::w, speaker::h, film[(from % speaker::seconds * fps + i) % film.size()].data(), at);
        }
    }
    explicit Camera(obs_source_t *source)
    {
        if (auto fps = std::getenv("STREAMERZ_TEST_SPEAKS")) {
            thread = std::thread([this, source, fps = std::clamp(unsigned(std::atoi(fps)), 5u, 60u)] { speak(source, fps); });
            return;
        }
        if (auto path = std::getenv("STREAMERZ_TEST_CLIP")) {
            thread = std::thread([this, source, path = std::string(path)] { play(source, path.c_str()); });
            return;
        }
        thread = std::thread([this, source] {
            std::vector<fixture::Head> heads(count);
            for (unsigned i = 0; i < count; ++i) {
                const float t = float(i) / rate, sway = t * 6.2831853f / 4;
                auto &head = heads[i];
                head.cx += .06f * std::sin(sway);
                head.yaw = .25f * std::sin(sway);
                head.smile = t >= 3 && t < 4.6f ? 1.f : 0.f;
                if (t >= 5.5f && t < 7)
                    head.cx = 5; // Far outside the picture.
            }
            std::vector<std::vector<uint32_t>> pictures(count);
            for (unsigned i = 0; going; ++i) {
                auto &pixels = pictures[i % count];
                if (pixels.empty())
                    pixels = heads[i % count].pixels(width, height);
                deliver(source, width, height, pixels.data(), os_gettime_ns());
                std::this_thread::sleep_for(std::chrono::milliseconds(1000 / rate));
            }
        });
    }
    ~Camera()
    {
        going = false;
        thread.join();
    }
};

// Ten milliseconds at a time, as a sound card gives them. Left: a low tone, where a click shows. Right: the beep.
struct Sound {
    std::atomic<bool> going{true};
    std::thread thread;
    explicit Sound(obs_source_t *source)
        : thread([this, source] {
              constexpr unsigned hz = 48000, n = hz / 100;
              const uint64_t from = os_gettime_ns() / second + 1;
              for (uint64_t i = 0; going; ++i) {
                  const uint64_t at = from * second + i * (second / 100);
                  os_sleepto_ns(at + second / 100);
                  float left[n], right[n];
                  for (unsigned k = 0; k < n; ++k) {
                      const double t = double((i * n + k) % hz) / hz * 6.283185307;
                      left[k] = .1f * float(std::sin(200 * t));
                      right[k] = i % 100 < 10 ? .5f * float(std::cos(1000 * t)) : 0;
                  }
                  obs_source_audio sound{};
                  sound.data[0] = reinterpret_cast<uint8_t *>(left);
                  sound.data[1] = reinterpret_cast<uint8_t *>(right);
                  sound.frames = n;
                  sound.speakers = SPEAKERS_STEREO;
                  sound.format = AUDIO_FORMAT_FLOAT_PLANAR;
                  sound.samples_per_sec = hz;
                  sound.timestamp = at;
                  obs_source_output_audio(source, &sound);
              }
          })
    {
    }
    ~Sound()
    {
        going = false;
        thread.join();
    }
};

#ifdef _WIN32
constexpr const char *camera_id = "dshow_input", *sound_ids[] = {"wasapi_input_capture", "wasapi_output_capture"};
#else
constexpr const char *camera_id = "v4l2_input", *sound_ids[] = {"pulse_input_capture", "pulse_output_capture"};
#endif

bool obs_module_load()
{
    // The version sets them apart from the real ones, which stay as they are and aren't used.
    for (auto one : sound_ids) {
        obs_source_info info{};
        info.id = one;
        info.version = 9;
        info.type = OBS_SOURCE_TYPE_INPUT;
        info.output_flags = OBS_SOURCE_AUDIO;
        info.get_name = [](void *) { return "Beeps"; };
        info.create = [](obs_data_t *, obs_source_t *source) -> void * { return new Sound(source); };
        info.destroy = [](void *sound) { delete static_cast<Sound *>(sound); };
        obs_register_source(&info);
    }
    static obs_source_info info{};
    info.id = camera_id;
    info.version = 9;
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_ASYNC_VIDEO;
    info.get_name = [](void *) { return "Drawn head"; };
    info.create = [](obs_data_t *, obs_source_t *source) -> void * { return new Camera(source); };
    info.destroy = [](void *camera) { delete static_cast<Camera *>(camera); };
    obs_register_source(&info);
    return true;
}
