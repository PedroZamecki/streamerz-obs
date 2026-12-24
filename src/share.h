// SPDX-License-Identifier: GPL-2.0-or-later
// Textures another program shows without a copy (share.cpp): they never leave the graphics card.
#pragma once
#include <obs-module.h>
#include <array>
#include <cstdint>

namespace streamerz {
// Pictures drawn ahead of the reader: one it shows, one ready and one being drawn.
constexpr uint32_t SLOTS = 3;

struct Plane {
    int file = -1;
    int32_t stride = 0, offset = 0;
};

// What the other program needs to open them, the same for every slot but the planes.
struct Textures {
    std::array<gs_texture_t *, SLOTS> drawn{};
    std::array<Plane, SLOTS> planes{};
    uint32_t format = 0;
    uint64_t modifier = 0;
};

// Both run inside the graphics context. False when this driver can't: nothing is left behind.
bool textures_make(Textures &textures, uint32_t width, uint32_t height);
void textures_free(Textures &textures);
// Sends the textures to the program of this user that listens at `path`, and closes our files of them.
bool textures_send(Textures &textures, const char *path);
} // namespace streamerz
