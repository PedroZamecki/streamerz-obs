// SPDX-License-Identifier: GPL-2.0-or-later
// A plugin for OBS with a camera that shows the drawn head, for tests in a whole OBS of their own: no device is ever
// opened. In 8 seconds the head sways, smiles, goes away and comes back. Built only with STREAMERZ_OBS_TEST.
#include "head.h"
#include <atomic>
#include <chrono>
#include <obs-module.h>
#include <util/platform.h>
#include <thread>

OBS_DECLARE_MODULE()

constexpr unsigned width = 1280, height = 720, rate = 15, count = 8 * rate;

struct Camera {
    std::atomic<bool> going{true};
    std::thread thread;
    explicit Camera(obs_source_t *source)
    {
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
                obs_source_frame frame{};
                frame.data[0] = reinterpret_cast<uint8_t *>(pixels.data());
                frame.linesize[0] = width * 4;
                frame.width = width;
                frame.height = height;
                frame.format = VIDEO_FORMAT_RGBA;
                frame.full_range = true;
                frame.timestamp = os_gettime_ns();
                obs_source_output_video(source, &frame);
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

bool obs_module_load()
{
    // The version sets it apart from the real one, which stays as it is and isn't used.
    static obs_source_info info{};
    info.id = "v4l2_input";
    info.version = 9;
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_ASYNC_VIDEO;
    info.get_name = [](void *) { return "Drawn head"; };
    info.create = [](obs_data_t *, obs_source_t *source) -> void * { return new Camera(source); };
    info.destroy = [](void *camera) { delete static_cast<Camera *>(camera); };
    obs_register_source(&info);
    return true;
}
