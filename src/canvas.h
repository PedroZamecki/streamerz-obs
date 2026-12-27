// SPDX-License-Identifier: GPL-2.0-or-later
// The canvases beside OBS's own, which requests name by their size (links.cpp, vertical.cpp, window.cpp).
#pragma once
#include <obs-module.h>

#if LIBOBS_API_MAJOR_VER >= 31
namespace streamerz {
struct Size {
    uint32_t width = 0, height = 0;
};

// The size a request asks for. False when it is none.
inline bool size_of(obs_data_t *in, Size &size)
{
    const long long width = obs_data_get_int(in, "width"), height = obs_data_get_int(in, "height");
    size = {static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
    return width > 0 && height > 0 && width <= 16384 && height <= 16384;
}

inline bool is_main(const obs_canvas_t *canvas)
{
    obs_canvas_t *main = obs_get_main_canvas();
    obs_canvas_release(main);
    // Only compared: OBS keeps it as long as it runs.
    return canvas == main;
}

inline bool is_other(obs_canvas_t *canvas, Size size)
{
    obs_video_info info{};
    return !is_main(canvas) && obs_canvas_get_video_info(canvas, &info) && info.base_width == size.width &&
           info.base_height == size.height;
}
} // namespace streamerz
#endif
