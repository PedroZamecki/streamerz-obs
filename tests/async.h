// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <obs-module.h>

inline void deliver(obs_source_t *source, unsigned width, unsigned height, uint32_t *pixels, uint64_t timestamp)
{
    obs_source_frame frame{};
    frame.data[0] = reinterpret_cast<uint8_t *>(pixels);
    frame.linesize[0] = width * 4;
    frame.width = width;
    frame.height = height;
    frame.format = VIDEO_FORMAT_RGBA;
    frame.full_range = true;
    frame.timestamp = timestamp;
    obs_source_output_video(source, &frame);
}
