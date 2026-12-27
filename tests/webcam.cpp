// SPDX-License-Identifier: GPL-2.0-or-later
// A pretend webcam under the real "Video Capture Device" of OBS on Linux, for tests in an OBS of their own:
//   LD_PRELOAD=webcam.so STREAMERZ_TEST_FPS=30 obs, with /dev/video99 as its device.
// It stands in for libv4l2, so OBS's own plugin opens it, takes its pictures and trusts its times, as with a real one.
// No device is ever opened. It shows the head of speaker.h, on the whole seconds of the system's clock.
#include "speaker.h"
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <linux/videodev2.h>
#include <mutex>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>
#include <vector>

namespace
{
constexpr uint64_t second = 1000000000;
struct Webcam {
    int fd = -1;
    static constexpr unsigned w = speaker::w, h = speaker::h, size = w * h * 2;
    unsigned fps = 30;
    std::vector<std::vector<uint8_t>> film, buffers;
    std::deque<unsigned> empty;
    std::deque<v4l2_buffer> full;
    std::mutex lock;
    std::atomic<bool> going{false};
    std::thread thread;

    void make()
    {
        if (auto text = std::getenv("STREAMERZ_TEST_FPS"))
            fps = std::clamp(unsigned(std::atoi(text)), 5u, 60u);
        auto part = [](uint32_t c, int n) { return float(c >> n & 255); };
        auto luma = [&](uint32_t c) { return uint8_t(16.5f + (.299f * part(c, 0) + .587f * part(c, 8) + .114f * part(c, 16)) * .859f); };
        for (auto &pixels : speaker::film(fps)) {
            film.emplace_back(size);
            for (unsigned k = 0; k < w * h; k += 2) {
                const auto a = pixels[k];
                auto to = &film.back()[k * 2];
                to[0] = luma(a);
                to[1] = uint8_t(128 + (-.169f * part(a, 0) - .331f * part(a, 8) + .5f * part(a, 16)) * .878f);
                to[2] = luma(pixels[k + 1]);
                to[3] = uint8_t(128 + (.5f * part(a, 0) - .419f * part(a, 8) - .081f * part(a, 16)) * .878f);
            }
        }
    }
    // As a USB camera: each picture has the time it was taken, and comes some milliseconds later, never evenly.
    void play()
    {
        timespec now{};
        clock_gettime(CLOCK_MONOTONIC, &now);
        const uint64_t from = uint64_t(now.tv_sec + 1);
        for (uint64_t i = 0; going; ++i) {
            const uint64_t at = from * second + i * second / fps, come = at + 9000000 + i * 7 % 13 * 500000;
            const timespec wake{time_t(come / second), long(come % second)};
            clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &wake, nullptr);
            std::lock_guard hold(lock);
            if (empty.empty())
                continue; // Nobody took the last ones: this one is lost, as with a real one.
            v4l2_buffer one{};
            one.index = empty.front();
            empty.pop_front();
            buffers[one.index] = film[(from % speaker::seconds * fps + i) % film.size()];
            one.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
            one.memory = V4L2_MEMORY_MMAP;
            one.bytesused = one.length = size;
            one.sequence = unsigned(i);
            one.flags = V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC | V4L2_BUF_FLAG_DONE | V4L2_BUF_FLAG_MAPPED;
            one.timestamp = {time_t(at / second), suseconds_t(at % second / 1000)};
            full.push_back(one);
            eventfd_write(fd, 1);
        }
    }
    void stop()
    {
        going = false;
        if (thread.joinable())
            thread.join();
        std::lock_guard hold(lock);
        empty.clear();
        full.clear();
        eventfd_t rest;
        while (!eventfd_read(fd, &rest)) {
        }
    }
    int fail(int why)
    {
        errno = why;
        return -1;
    }
    int control(unsigned long request, void *arg)
    {
        switch (request) {
        case VIDIOC_QUERYCAP: {
            auto &cap = *static_cast<v4l2_capability *>(arg);
            cap = {};
            strcpy(reinterpret_cast<char *>(cap.driver), "pretend");
            strcpy(reinterpret_cast<char *>(cap.card), "Pretend webcam");
            strcpy(reinterpret_cast<char *>(cap.bus_info), "test");
            cap.device_caps = V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING;
            cap.capabilities = cap.device_caps | V4L2_CAP_DEVICE_CAPS;
            return 0;
        }
        case VIDIOC_ENUMINPUT: {
            auto &in = *static_cast<v4l2_input *>(arg);
            if (in.index)
                return fail(EINVAL);
            in = {};
            strcpy(reinterpret_cast<char *>(in.name), "Camera");
            in.type = V4L2_INPUT_TYPE_CAMERA;
            return 0;
        }
        case VIDIOC_G_INPUT:
            *static_cast<int *>(arg) = 0;
            return 0;
        case VIDIOC_S_INPUT:
            return 0;
        case VIDIOC_ENUM_FMT: {
            auto &format = *static_cast<v4l2_fmtdesc *>(arg);
            if (format.index)
                return fail(EINVAL);
            format.pixelformat = V4L2_PIX_FMT_YUYV;
            strcpy(reinterpret_cast<char *>(format.description), "YUYV 4:2:2");
            return 0;
        }
        case VIDIOC_G_FMT:
        case VIDIOC_S_FMT:
        case VIDIOC_TRY_FMT: {
            auto &pix = static_cast<v4l2_format *>(arg)->fmt.pix;
            pix = {};
            pix.width = w;
            pix.height = h;
            pix.pixelformat = V4L2_PIX_FMT_YUYV;
            pix.field = V4L2_FIELD_NONE;
            pix.bytesperline = w * 2;
            pix.sizeimage = size;
            pix.colorspace = V4L2_COLORSPACE_SRGB;
            return 0;
        }
        case VIDIOC_G_PARM:
        case VIDIOC_S_PARM: {
            auto &one = static_cast<v4l2_streamparm *>(arg)->parm.capture;
            one = {};
            one.capability = V4L2_CAP_TIMEPERFRAME;
            one.timeperframe = {1, fps};
            return 0;
        }
        case VIDIOC_REQBUFS: {
            auto &asked = *static_cast<v4l2_requestbuffers *>(arg);
            stop();
            asked.count = std::min(asked.count, 4u);
            buffers.assign(asked.count, std::vector<uint8_t>(size));
            return 0;
        }
        case VIDIOC_QUERYBUF: {
            auto &one = *static_cast<v4l2_buffer *>(arg);
            if (one.index >= buffers.size())
                return fail(EINVAL);
            one.length = size;
            one.m.offset = one.index * size;
            return 0;
        }
        case VIDIOC_QBUF: {
            std::lock_guard hold(lock);
            empty.push_back(static_cast<v4l2_buffer *>(arg)->index);
            return 0;
        }
        case VIDIOC_DQBUF: {
            std::lock_guard hold(lock);
            if (full.empty())
                return fail(EAGAIN);
            eventfd_t one;
            eventfd_read(fd, &one);
            *static_cast<v4l2_buffer *>(arg) = full.front();
            full.pop_front();
            return 0;
        }
        case VIDIOC_STREAMON:
            going = true;
            thread = std::thread([this] { play(); });
            return 0;
        case VIDIOC_STREAMOFF:
            stop();
            return 0;
        }
        return fail(ENOTTY);
    }
};
Webcam *webcam;
} // namespace

#define OPEN extern "C" __attribute__((visibility("default")))
OPEN int v4l2_open(const char *path, int, ...)
{
    // Every other one, a real camera above all, stays closed.
    if (strcmp(path, "/dev/video99") || webcam) {
        errno = ENODEV;
        return -1;
    }
    webcam = new Webcam;
    webcam->make();
    return webcam->fd = eventfd(0, EFD_NONBLOCK | EFD_SEMAPHORE | EFD_CLOEXEC);
}
OPEN int v4l2_close(int fd)
{
    if (!webcam || fd != webcam->fd)
        return -1;
    webcam->stop();
    delete webcam;
    webcam = nullptr;
    return close(fd);
}
OPEN int v4l2_ioctl(int fd, unsigned long request, ...)
{
    va_list more;
    va_start(more, request);
    auto arg = va_arg(more, void *);
    va_end(more);
    return webcam && fd == webcam->fd ? webcam->control(request, arg) : (errno = EBADF, -1);
}
OPEN void *v4l2_mmap(void *, size_t, int, int, int, int64_t offset)
{
    return webcam->buffers[size_t(offset) / webcam->size].data();
}
OPEN int v4l2_munmap(void *, size_t)
{
    return 0;
}
