// SPDX-License-Identifier: GPL-2.0-or-later
// libobs alone, with a small picture: no OBS profile, network, recording or stream. Run inside xvfb-run.
#pragma once
#include <obs-module.h>
#ifndef _WIN32
#include <obs-nix-platform.h>
#include <X11/Xlib.h>
#ifdef STREAMERZ_FACE_TEST
#include <wayland-client.h>
#endif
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
    Display *display = nullptr;
#ifdef STREAMERZ_FACE_TEST
    wl_display *wayland = nullptr;
#endif
#endif
    obs_video_info info{};

    explicit Isolated(uint32_t rate, uint32_t width = 320, uint32_t height = 180)
    {
#ifndef _WIN32
#ifdef STREAMERZ_FACE_TEST
        // The real graphics card without a screen: scripts/on-card.sh.
        if (!std::getenv("DISPLAY")) {
            wayland = wl_display_connect(nullptr);
            check(wayland, "Wayland display");
            obs_set_nix_platform(OBS_NIX_PLATFORM_WAYLAND);
            obs_set_nix_platform_display(wayland);
        }
        if (!wayland)
#endif
        {
            XInitThreads();
            display = XOpenDisplay(nullptr);
            check(display, "X display");
            obs_set_nix_platform(OBS_NIX_PLATFORM_X11_EGL);
            obs_set_nix_platform_display(display);
        }
#endif
        check(obs_startup("en-US", nullptr, nullptr), "libobs");
#ifdef _WIN32
        info.graphics_module = "libobs-d3d11.dll";
#else
        info.graphics_module = "libobs-opengl.so";
#endif
        info.fps_num = rate;
        info.fps_den = 1;
        info.base_width = info.output_width = width;
        info.base_height = info.output_height = height;
        info.output_format = VIDEO_FORMAT_RGBA;
        check(obs_reset_video(&info) == OBS_VIDEO_SUCCESS, "libobs graphics");
    }
    ~Isolated()
    {
        obs_wait_for_destroy_queue();
        obs_shutdown();
#ifndef _WIN32
        if (display)
            XCloseDisplay(display);
#ifdef STREAMERZ_FACE_TEST
        if (wayland)
            wl_display_disconnect(wayland);
#endif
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
