// SPDX-License-Identifier: GPL-2.0-or-later
// Original orthographic head. All coordinates in units of the outer eye span.
#pragma once
#include "tracking.h"
#include <vector>

namespace fixture
{
using face::Point;
struct Head {
    float cx = .5f, cy = .47f, scale = .295f, tilt = 0, light = 1;
    bool dark = false, glasses = false, blur = false;
    Point project(float x, float y, float z = 0) const
    {
        return {cx + scale * (x * std::cos(tilt) - y * std::sin(tilt)) * 9 / 16,
                cy + scale * (y * std::cos(tilt) + x * std::sin(tilt)), z * scale * 9 / 16};
    }
    face::Face truth() const
    {
        face::Face f;
        f.serial = 1;
        f.scores.fill(.9f);
        f.points.fill(project(0, .1f));
        f.points[33] = project(-.5f, 0);
        f.points[263] = project(.5f, 0);
        f.points[159] = project(-.31f, -.05f);
        f.points[386] = project(.31f, -.05f);
        f.points[168] = project(0, .02f);
        f.points[103] = project(-.46f, -.54f);
        f.points[332] = project(.46f, -.54f);
        f.points[10] = project(0, -.72f);
        f.points[1] = project(0, .30f, -.18f);
        f.points[50] = project(-.4f, .26f);
        f.points[280] = project(.4f, .26f);
        constexpr unsigned outer[] = {61, 40, 37, 0, 267, 270, 291, 321, 314, 17, 84, 91};
        constexpr unsigned inner[] = {78, 80, 82, 13, 312, 310, 308, 318, 317, 14, 87, 88};
        for (unsigned i = 0; i < 12; ++i) {
            float t = float(i) * .523598776f, x = -std::cos(t), y = -std::sin(t);
            f.points[outer[i]] = project(.29f * x, .56f + .114f * y - .065f * x * x);
            f.points[inner[i]] = project(.24f * x, .56f + .055f * y - .055f * x * x);
        }
        return f;
    }
    static float sq(float x) { return x * x; }
    uint32_t pixel(float u, float v) const
    {
        float dx = (u - cx) * 16 / 9 / scale, dy = (v - cy) / scale;
        float x = dx * std::cos(tilt) + dy * std::sin(tilt), y = dy * std::cos(tilt) - dx * std::sin(tilt);
        float a = std::abs(x);
        auto ellipse = [](float s, float t, float rx, float ry) { return sq(s / rx) + sq(t / ry); };
        auto rgb = [&](uint32_t c, float value = 1) {
            auto channel = [&](int n) {
                return std::min(255u, unsigned(((c >> n) & 255) * std::max(0.f, value) * light));
            };
            return 0xff000000 | channel(16) | (channel(8) << 8) | (channel(0) << 16);
        };
        unsigned skin = dark ? 0xa36146 : 0xf5b893;
        auto backdrop = rgb(0x586187, .4f + .55f * u + .32f * v);
        if (ellipse(dx, dy - 1.93f, 1.56f, .88f) < 1)
            backdrop = rgb(0x39998d, .77f + .29f * u);
        if (a < .32f && y > .71f && ellipse(x, y - .85f, .34f, .43f) < 1)
            backdrop = rgb(skin, .7f);
        if (ellipse(a - .72f, y - .18f, .125f, .225f) < 1)
            backdrop = rgb(skin, .84f);
        auto dome = ellipse(x, y + .12f, .79f, .93f);
        if (dome < 1)
            backdrop = rgb(0x382630, .83f + .42f * std::sqrt(1 - dome));
        float r = ellipse(x, y - .05f, .736f - .106f * std::max(0.f, y), .93f);
        if (r >= 1 || y < -.7f + .58f * x * x - .08f * std::sin(x * 8))
            return backdrop;
        float z = std::sqrt(1 - r);
        float diffuse = .54f + .52f * z - .17f * x - .085f * y;
        float eye = ellipse(a - .31f, y, .186f, .092f);
        if (glasses && (std::abs(ellipse(a - .31f, y, .26f, .18f) - 1) < .14f || (a < .06f && std::abs(y) < .016f)))
            return rgb(0x463849);
        if (eye < 1) {
            if (ellipse(a - .29f, y + .035f, .021f, .021f) < 1)
                return rgb(0xfffaff);
            if (ellipse(a - .31f, y, .043f, .065f) < 1)
                return rgb(0x211925);
            if (ellipse(a - .31f, y, .081f, .094f) < 1)
                return rgb(0x437675, .86f + y * 2);
            return rgb(0xfff7ef, 1 - .14f * eye);
        }
        if (eye < 1.28f && y < 0)
            return rgb(0x452829);
        if (ellipse(a - .313f, y + .185f - .9f * sq(a - .31f), .196f, .032f) < 1)
            return rgb(0x45303a);
        float lip = y - .56f + .065f * sq(x / .29f);
        if (ellipse(x, lip, .29f, .114f) < 1) {
            if (ellipse(x, lip, .24f, .055f) < 1)
                return rgb(lip < .01f ? 0xffeee8 : 0x672628);
            return rgb(dark ? 0x90413d : 0xd76e69, diffuse);
        }
        float nose = ellipse(x, y - .285f, .128f, .074f);
        if (ellipse(a - .092f, y - .335f, .029f, .013f) < 1)
            return rgb(0x7e4135);
        diffuse += .13f * std::exp(-nose) - .18f * std::exp(-ellipse(x - .065f, y - .35f, .132f, .045f));
        diffuse -= .10f * std::exp(-ellipse(x - .072f, y - .18f, .05f, .16f));
        return rgb(skin, diffuse);
    }

    std::vector<uint32_t> pixels(unsigned w, unsigned h) const
    {
        std::vector<uint32_t> data(w * h);
        for (unsigned j = 0; j < h; ++j)
            for (unsigned i = 0; i < w; ++i)
                data[j * w + i] = pixel((i + .5f) / w, (j + .5f) / h);
        if (blur) {
            auto copy = data;
            for (unsigned i = 2; i + 2 < w * h; ++i) {
                data[i] = 0xff000000;
                for (int shift : {0, 8, 16}) {
                    unsigned sum = 0;
                    for (int d = -2; d <= 2; ++d)
                        sum += copy[i + d] >> shift & 255;
                    data[i] |= (sum / 5) << shift;
                }
            }
        }
        return data;
    }
};
} // namespace fixture
