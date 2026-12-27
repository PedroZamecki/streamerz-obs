// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "tracking.h"

namespace face
{
struct Key {
    float seconds = 0;
    Point value;
    float w = 0;
};
struct Channel {
    std::vector<Key> keys;
    bool step = false;

    Key at(float t, bool rotation = false) const
    {
        auto b = std::upper_bound(keys.begin(), keys.end(), t, [](float v, const Key &k) { return v < k.seconds; });
        if (b == keys.begin())
            return keys.front();
        auto &a = b[-1];
        if (step || b == keys.end())
            return a;
        float v = (t - a.seconds) / (b->seconds - a.seconds), u = 1 - v;
        if (rotation) {
            float dot = a.value.dot(b->value) + a.w * b->w;
            if (std::abs(dot) < .9995f) {
                float theta = std::acos(std::abs(dot));
                u = std::sin(u * theta) / std::sin(theta);
                v = std::sin(v * theta) / std::sin(theta);
            }
            if (dot < 0)
                v = -v;
        }
        return {t, a.value * u + b->value * v, a.w * u + b->w * v};
    }
};
struct Animation {
    Channel translation, rotation, scale;
    float duration = 0;

    // Keys that are all the same place a look, and never move it.
    bool still() const
    {
        for (auto c : {&translation, &rotation, &scale})
            for (auto &k : c->keys)
                if (auto &a = c->keys.front(); (k.value - a.value).length() > 0 || k.w != a.w)
                    return false;
        return true;
    }
};
} // namespace face
