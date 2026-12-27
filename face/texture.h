// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <vector>

namespace face
{
struct Texture {
    unsigned w = 0, h = 0;
    std::vector<uint8_t> rgba;
    static Texture decode(const uint8_t *bytes, unsigned count);
    std::array<float, 4> sample(float u, float v) const;
};
} // namespace face
