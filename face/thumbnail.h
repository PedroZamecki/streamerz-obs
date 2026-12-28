// SPDX-License-Identifier: GPL-2.0-or-later
// Shared by the build of the gallery and the import of one design.
#pragma once
#include <QImage>

namespace face
{
constexpr int tile = 144;

inline QImage thumbnail(Look look)
{
    Preview shot;
    shot.head.cy = .56f;
    if (look.group != "shape")
        shot.head.yaw = -.2f;
    auto cue = [&](int trigger) {
        if (trigger >= 0 && !shot.active)
            shot.doing(names[trigger]);
    };
    cue(look.when);
    for (auto &part : look.magic)
        cue(part.when);
    for (auto &bend : look.bends)
        cue(bend.when);
    Layer layer;
    if (look.duration) {
        layer.started = 1;
        layer.elapsed = look.impact ? std::min(look.duration * .95f, look.impact + .06f) : look.duration * .5f;
    }
    layer.look = std::make_shared<Look>(std::move(look));
    auto rgb = shot.draw({layer});
    if (rgb.empty())
        throw std::runtime_error("could not render a preview");
    QImage image(reinterpret_cast<const uchar *>(rgb.data()), preview_size, preview_size, QImage::Format_RGB888);
    return image.scaled(tile, tile, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}
} // namespace face
