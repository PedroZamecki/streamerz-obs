// SPDX-License-Identifier: GPL-2.0-or-later
// Looks on a mannequin, so that they can be chosen and written with no camera and nobody in the picture.
#pragma once
#include "behind.h"
#include "dummy.h"
#include "scene.h"
#include <util/platform.h>

namespace face
{
constexpr unsigned preview_size = 360;

struct Preview {
    drawn::Dummy head;
    unsigned active = 0;

    // The face the words ask for.
    bool doing(const std::string &words)
    {
        for (size_t at = 0; at < words.size();) {
            auto end = std::min(words.find(',', at), words.size());
            auto word = words.substr(at, end - at);
            at = end + 1;
            float *moves[Count][2] = {{&head.open}, {&head.brows}, {&head.smile}, {&head.left, &head.right}, {&head.left}, {&head.right}, {&head.kiss}};
            unsigned i = 0;
            while (i < Count && word != names[i])
                ++i;
            if (i == Count)
                return false;
            active |= 1u << i;
            for (auto m : moves[i])
                if (m)
                    *m = 1;
        }
        return true;
    }

    // Red, green and blue, a byte each. Empty when the graphics card says no.
    std::string draw(const std::vector<Layer> &layers) const
    {
        constexpr unsigned n = preview_size;
        using People = Card::Cutout;
        std::vector<float> cover;
        auto dummy = head;
        dummy.marks = active;
        for (auto &l : layers)
            dummy.marks = dummy.marks || (!l.look->bends.empty() && l.look->magic.empty());
        auto pixels = dummy.pixels(n, n, &cover);
        auto data = reinterpret_cast<const uint8_t *>(pixels.data());
        auto truth = head.truth(n, n);
        std::array<Shown, limit> shown{};
        auto &f = shown[0];
        f.pose = head.pose(n, n);
        for (unsigned k = 0; k < points; ++k) {
            auto &p = truth.at[k], &o = f.pose.origin;
            f.on[k] = f.pose.turn.back() * Point{p.x - o.x, o.y - p.y, p.z - o.z} * (1 / f.pose.scale);
        }
        f.serial = 1;
        f.active = active;
        f.here.value = 1;

        Scene scene;
        gs_texrender_t *plain = nullptr, *whole = nullptr;
        gs_stagesurf_t *copy = nullptr;
        Tone tone;
        PixelPass pass;
        Backdrop back;
        Behind behind;
        gs_texture_t *checks = nullptr, *known = nullptr;
        for (auto &l : layers)
            if (l.look->when < 0 || (active >> l.look->when & 1)) {
                auto &t = l.look->tone;
                float k = l.options.opacity;
                tone = {tone.gray + t.gray * k, tone.warm + t.warm * k, tone.contrast + t.contrast * k, tone.bright + t.bright * k, tone.edge + t.edge * k};
                if (l.look->shader && k > 0) {
                    pass = l.look->shader;
                    pass.strength = k;
                }
                back = back.with(l.look->behind, k);
            }
        // Where the mannequin is, as the model of people would say it.
        std::vector<float> people(back ? People::w * People::h : 0);
        for (unsigned i = 0; i < people.size(); ++i) {
            const unsigned x = i % People::w, y = i / People::w, x1 = ((x + 1) * n - 1) / People::w, y1 = ((y + 1) * n - 1) / People::h;
            unsigned count = 0;
            for (unsigned v = y * n / People::h; v <= y1; ++v)
                for (unsigned u = x * n / People::w; u <= x1; ++u, ++count)
                    people[i] += cover[v * n + u];
            people[i] /= float(count);
        }
        obs_enter_graphics();
        auto picture = gs_texture_create(n, n, GS_RGBA, 1, &data, 0);
        copy = gs_stagesurface_create(n, n, GS_RGBA);
        bool ok = picture && copy && scene.ready();
        if (ok) {
            // What pops up or flies has had a second and a half to do so.
            scene.settle(layers, shown, float(n), float(n));
            auto image = (tone || pass) ? render(plain, n, n, [&] { scene.toned(picture, tone, pass, 1.5); }) : picture;
            if (image && back) {
                auto from = reinterpret_cast<const uint8_t *>(people.data());
                known = gs_texture_create(People::w, People::h, GS_R32F, 1, &from, 0);
                image = known ? behind.draw(scene, picture, image, n, n, back, 1, 1, 0, known) : nullptr;
            }
            if (back.clear > 0) {
                // Nothing there, as drawing programs show it.
                std::vector<uint32_t> squares(n * n);
                for (unsigned i = 0; i < n * n; ++i)
                    squares[i] = (i % n / 20 + i / n / 20) % 2 ? 0xffe5e4e4u : 0xfffafafau;
                auto from = reinterpret_cast<const uint8_t *>(squares.data());
                checks = gs_texture_create(n, n, GS_RGBA, 1, &from, 0);
            }
            auto out = image ? render(whole, n, n, [&] {
                if (checks)
                    sprite(checks, n, n);
                if (back)
                    gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
                sprite(image, n, n);
                scene.draw(image, float(n), float(n), shown, layers, .62f);
            }) : nullptr;
            ok = out != nullptr;
            if (ok)
                gs_stage_texture(copy, out);
        }
        obs_leave_graphics();
        // The card draws meanwhile. OBS's own pictures don't wait for this one.
        if (ok)
            os_sleep_ms(50);
        std::string rgb;
        obs_enter_graphics();
        uint8_t *p;
        uint32_t stride;
        if (ok && gs_stagesurface_map(copy, &p, &stride)) {
            rgb.reserve(size_t(n) * n * 3);
            for (unsigned y = 0; y < n; ++y)
                for (unsigned x = 0; x < n; ++x)
                    rgb.append(reinterpret_cast<const char *>(p) + size_t(y) * stride + x * 4, 3);
            gs_stagesurface_unmap(copy);
        }
        scene.clear();
        behind.clear();
        gs_texture_destroy(checks);
        gs_texture_destroy(known);
        gs_texrender_destroy(plain);
        gs_texrender_destroy(whole);
        gs_stagesurface_destroy(copy);
        gs_texture_destroy(picture);
        obs_leave_graphics();
        return rgb;
    }
};

inline std::string base64(const std::string &in)
{
    static constexpr char letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    for (size_t i = 0; i < in.size(); i += 3) {
        unsigned left = unsigned(std::min<size_t>(in.size() - i, 3)), v = 0;
        for (unsigned k = 0; k < 3; ++k)
            v = v << 8 | (k < left ? uint8_t(in[i + k]) : 0);
        for (unsigned k = 0; k < 4; ++k)
            out += k <= left ? letters[v >> (18 - 6 * k) & 63] : '=';
    }
    return out;
}
} // namespace face
