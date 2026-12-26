// SPDX-License-Identifier: GPL-2.0-or-later
// libobs alone, with a small picture: no OBS profile, network, recording or stream. Run inside xvfb-run.
#pragma once
#include <obs-module.h>
#ifndef _WIN32
#include <obs-nix-platform.h>
#include <X11/Xlib.h>
#endif
#include <cstdio>
#include <cstdlib>

static void check(bool ok, const char *what)
{
    if (!ok) {
        fprintf(stderr, "Failed: %s\n", what);
        std::exit(1);
    }
}

struct Isolated {
#ifndef _WIN32
    Display *display;
#endif
    obs_video_info info{};

    explicit Isolated(uint32_t rate)
    {
#ifndef _WIN32
        XInitThreads();
        display = XOpenDisplay(nullptr);
        check(display, "X display");
        obs_set_nix_platform(OBS_NIX_PLATFORM_X11_EGL);
        obs_set_nix_platform_display(display);
#endif
        check(obs_startup("en-US", nullptr, nullptr), "libobs");
#ifdef _WIN32
        info.graphics_module = "libobs-d3d11.dll";
#else
        info.graphics_module = "libobs-opengl.so";
#endif
        info.fps_num = rate;
        info.fps_den = 1;
        info.base_width = info.output_width = 320;
        info.base_height = info.output_height = 180;
        info.output_format = VIDEO_FORMAT_RGBA;
        check(obs_reset_video(&info) == OBS_VIDEO_SUCCESS, "libobs graphics");
    }
    ~Isolated()
    {
        obs_wait_for_destroy_queue();
        obs_shutdown();
#ifndef _WIN32
        XCloseDisplay(display);
#endif
    }

    // As tall as this one is wide.
    obs_canvas_t *vertical() const
    {
        obs_video_info tall = info;
        tall.base_width = tall.output_width = info.base_height;
        tall.base_height = tall.output_height = info.base_width;
        obs_canvas_t *canvas = obs_canvas_create("Vertical", &tall, PROGRAM);
        check(canvas, "vertical canvas");
        return canvas;
    }
};
