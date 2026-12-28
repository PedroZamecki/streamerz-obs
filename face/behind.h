// SPDX-License-Identifier: GPL-2.0-or-later
// What is behind the people in the picture. The model that tells them apart and all of the drawing stay on the
// graphics card, and what it says of a picture is used on that same picture.
#pragma once
#include "compute.h"
#include "scene.h"

namespace face
{
class Behind
{
    std::shared_ptr<Card> card;
    Card::Cutout cutout;
    gs_texrender_t *copy = nullptr, *room[2]{}, *out = nullptr;
    uint64_t looked = 0, seen = 0, again = 0, wait = 0, asked = 0;

    void forget()
    {
        cutout.clear();
        card = nullptr;
        looked = 0;
    }
    gs_texture_t *shrunk(Scene &scene, gs_texture_t *camera)
    {
        if (!copy)
            copy = gs_texrender_create(GS_RGBA_UNORM, GS_ZS_NONE);
        return copy ? render(copy, Card::Cutout::w, Card::Cutout::h, [&] { scene.shrunk(camera, Card::Cutout::w, Card::Cutout::h); }) : nullptr;
    }
    gs_texture_t *look(Scene &scene, gs_texture_t *camera, uint64_t now, uint64_t taken, unsigned hz)
    {
        warm(now);
        if (!card || !card->ready())
            return nullptr;
        // Once for each picture, or a little early, so that one that comes a moment sooner isn't left out.
        if (looked && (taken == seen || (hz && now >= looked && now < looked + 900000000 / hz)))
            return cutout.mask;
        auto picture = shrunk(scene, camera);
        if (!picture || !card->find(picture, cutout))
            return nullptr;
        looked = now;
        seen = taken;
        wait = 0;
        return cutout.mask;
    }

    bool prepare(Scene &scene, gs_texture_t *camera, gs_texture_t *image, unsigned w, unsigned h, const Backdrop &of, uint64_t now,
                 uint64_t taken, unsigned hz, gs_texture_t *known, gs_texture_t *&mask, gs_texture_t *&blurred)
    {
        mask = !known ? look(scene, camera, now, taken, hz) : shrunk(scene, camera) ? known : nullptr;
        blurred = nullptr;
        if (of.blur > 0) {
            // What is behind, at a quarter of the size and without the people, or they would shine around themselves.
            const unsigned rw = std::max(1u, w / 4), rh = std::max(1u, h / 4);
            for (auto &r : room)
                if (!r)
                    r = gs_texrender_create(GS_RGBA16F, GS_ZS_NONE);
            const float reach = of.blur * .09f * float(rh);
            for (unsigned i = 0; i < 3; ++i) {
                auto from = blurred;
                blurred = render(room[i & 1], rw, rh, [&] {
                    if (!i)
                        scene.emptied(image, mask, rw, rh);
                    else
                        scene.blurred(from, rw, rh, i == 1 ? reach / float(rw) : 0, i == 1 ? 0 : reach / float(rh));
                });
                if (!blurred)
                    return false;
            }
        } else if (room[0] || room[1]) {
            for (auto &r : room) {
                gs_texrender_destroy(r);
                r = nullptr;
            }
        }
        return true;
    }

  public:
    bool active() const { return card || copy || room[0] || room[1] || out || cutout.mask; }
    static bool able()
    {
        obs_enter_graphics();
        const bool can = !Card::shared(Card::People)->failed();
        obs_leave_graphics();
        return can;
    }
    // Has the model made ahead of its first picture.
    void warm(uint64_t now)
    {
        if (!asked)
            asked = now;
        if (card && card->failed()) {
            forget();
            wait = wait ? std::min<uint64_t>(wait * 2, 60000000000) : 1000000000;
            again = now + wait;
        }
        if (!card && now >= again) {
            card = Card::shared(Card::People);
            // Making it takes a while, so OBS's thread for slow things does.
            obs_queue_task(
                OBS_TASK_DESTROY,
                [](void *data) {
                    std::unique_ptr<std::shared_ptr<Card>> it(static_cast<std::shared_ptr<Card> *>(data));
                    (*it)->make();
                },
                new std::shared_ptr<Card>(card), false);
        }
    }
    bool settled(uint64_t now) const { return (card && card->ready()) || (asked && now > asked + 1000000000); }
    // While nothing is known yet, or no longer, all of it is room: what a person hides never shows by accident.
    // `camera` is what the model sees, and `image` the same picture as it will be shown. It was taken at `taken`, and
    // `hz` is how often to look at most, or 0 for each one. With `known` there is nothing to look for.
    gs_texture_t *draw(Scene &scene, gs_texture_t *camera, gs_texture_t *image, unsigned w, unsigned h, const Backdrop &of, uint64_t now,
                       uint64_t taken, unsigned hz, gs_texture_t *known = nullptr)
    {
        gs_texture_t *mask = nullptr, *blurred = nullptr;
        if (!prepare(scene, camera, image, w, h, of, now, taken, hz, known, mask, blurred))
            return nullptr;
        return render(out, w, h, [&] { scene.behind(image, copy ? gs_texrender_get_texture(copy) : nullptr, mask, blurred, of, w, h); });
    }
    // Draws straight onto the current target when nothing after it needs to read the finished picture.
    bool draw_direct(Scene &scene, gs_texture_t *camera, gs_texture_t *image, unsigned w, unsigned h, const Backdrop &of, uint64_t now,
                     uint64_t taken, unsigned hz, gs_texture_t *known = nullptr)
    {
        if (out) {
            gs_texrender_destroy(out);
            out = nullptr;
        }
        gs_texture_t *mask = nullptr, *blurred = nullptr;
        if (!prepare(scene, camera, image, w, h, of, now, taken, hz, known, mask, blurred))
            return false;
        gs_blend_state_push();
        gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
        scene.behind(image, copy ? gs_texrender_get_texture(copy) : nullptr, mask, blurred, of, w, h);
        gs_blend_state_pop();
        return true;
    }
#ifdef _WIN32
    void lost()
    {
        cutout.lost();
        if (card)
            card->lost();
        forget();
    }
#endif
    void clear()
    {
        forget();
        for (auto r : {&copy, &room[0], &room[1], &out}) {
            gs_texrender_destroy(*r);
            *r = nullptr;
        }
        again = wait = asked = 0;
    }
};
} // namespace face
