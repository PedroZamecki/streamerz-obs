// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <array>
#include <map>
#include <string>
#include <vector>

// Compare the contribution of the effect, independent of background rounding.
// Each sparse reference stores the absolute RGB difference per 16 x 16 tile.
static bool matches_reference(const std::string &name, const std::vector<uint32_t> &base,
                              const std::vector<uint32_t> &filtered)
{
    using Tiles = std::vector<std::pair<int, int>>;
    static const std::map<std::string, Tiles> references = {
#include "gallery.inc"
    };
    auto found = references.find(name);
    if (found == references.end())
        return false;
    std::array<int, 80 * 45> tiles{};
    for (size_t i = 0; i < base.size(); ++i) {
        if (base[i] == filtered[i])
            continue;
        int delta = 0;
        for (unsigned shift : {0,8,16})
            delta += std::abs(int((base[i] >> shift) & 255) - int((filtered[i] >> shift) & 255));
        tiles[i / (1280 * 16) * 80 + i / 16 % 80] += delta;
    }
    int total = 0, error = 0;
    for (auto [i, expected] : found->second) {
        tiles[i] -= expected;
        total += expected;
    }
    for (int tile : tiles)
        error += std::abs(tile);
    return total && double(error) / total < .08;
}
