// SPDX-License-Identifier: GPL-2.0-or-later
#include "texture.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <stdexcept>

// The pinned ncnn source already includes this decoder. No filenames, HDR or other formats.
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_MAX_DIMENSIONS 2048
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

namespace face
{
Texture Texture::decode(const uint8_t *bytes, unsigned count)
{
    int width = 0, height = 0, channels = 0;
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> image(
        stbi_load_from_memory(bytes, int(count), &width, &height, &channels, 4), stbi_image_free);
    if (!image || width < 1 || height < 1)
        throw std::runtime_error("use an embedded PNG or JPEG up to 2048 by 2048");
    return {unsigned(width), unsigned(height), {image.get(), image.get() + size_t(width) * height * 4}};
}

std::array<float, 4> Texture::sample(float u, float v) const
{
    unsigned x = std::min(w - 1, unsigned((u - std::floor(u)) * w));
    unsigned y = std::min(h - 1, unsigned((v - std::floor(v)) * h));
    auto p = rgba.data() + 4 * (size_t(y) * w + x);
    return {p[0] / 255.f, p[1] / 255.f, p[2] / 255.f, p[3] / 255.f};
}
} // namespace face
