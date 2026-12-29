// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "assets.h"

namespace face
{
inline void substitute(Json &j, const std::map<std::string, Json> &values)
{
    if (j.kind == Json::Text && !j.text.empty() && j.text.front() == '$') {
        auto it = values.find(j.text.substr(1));
        if (it == values.end())
            throw std::runtime_error("unknown variable " + j.text);
        j = it->second;
        return;
    }
    for (auto &v : j.list)
        substitute(v, values);
    for (auto &entry : j.map)
        substitute(entry.second, values);
}

inline void variables(Json &j, const Json &input)
{
    std::map<std::string, Json> values;
    if (j["variables"] && j["variables"].kind != Json::Map)
        throw std::runtime_error("variables must be an object");
    for (auto &[name, spec] : j["variables"].map) {
        if (spec["default"].kind != Json::Number && spec["default"].kind != Json::Text)
            throw std::runtime_error("give a number or colour default for " + name);
        auto &v = input[name.c_str()] ? input[name.c_str()] : spec["default"];
        if (spec["default"].kind == Json::Text) {
            if (v.kind != Json::Text || v.text.size() != 7 || v.text[0] != '#' ||
                v.text.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos)
                throw std::runtime_error("expected a colour for " + name);
        } else {
            auto low = spec["min"].num(0, -10000, 10000);
            auto high = spec["max"].num(1, low, 10000);
            if (v.kind != Json::Number || float(v.number) < low || float(v.number) > high)
                throw std::runtime_error("value outside the range for " + name);
        }
        values.emplace(name, v);
    }
    for (auto &entry : input.map)
        if (!values.count(entry.first))
            throw std::runtime_error("unknown value " + entry.first);
    substitute(j, values);
}

inline void animate_look(Look &look, const Json &keys)
{
    if (!keys)
        return;
    auto &a = look.animation;
    if (a.duration || keys.list.size() < 2 || keys.list.size() > 256)
        throw std::runtime_error("use 2 to 256 keys on a look without a model animation");
    float distance = 0, largest = 0;
    for (auto &key : keys.list) {
        auto point = [&](const Json &v) {
            if (!v)
                return Point{};
            if (v.list.size() != 3)
                throw std::runtime_error("give three coordinates in a key");
            auto get = [&](int i) { return v.list[i].num(0, -360, 360); };
            return Point{get(0), get(1), get(2)};
        };
        float at = key["seconds"].num(-1, 0, 600);
        if (a.scale.keys.empty() ? at != 0 : at <= a.duration)
            throw std::runtime_error("keys start at zero and increase in time");
        auto move = point(key["move"]);
        auto r = point(key["turn"]) * .017453293f;
        auto q = Turn::from({0, 0, r.z}) * Turn::from({0, r.y, 0}) * Turn::from({r.x, 0, 0});
        float scale = key["scale"].num(1, .01f, 5);
        a.translation.keys.push_back({at, move});
        a.rotation.keys.push_back({at, {q.x, q.y, q.z}, q.w});
        a.scale.keys.push_back({at, {scale, scale, scale}});
        a.duration = at;
        largest = std::max(largest, scale);
        distance = std::max(distance, move.length());
    }
    look.reach = look.reach * largest + distance;
    if (look.reach > 60)
        throw std::runtime_error("keep the animation within 60 cm");
}

// Beside the look, else one that came with the gallery: a look started from there needs no copy.
inline std::vector<uint8_t> local_asset(const std::string &path, const std::string &name)
{
    if (name.empty() || name == "." || name == ".." || name.find_first_of("/\\:") != std::string::npos)
        throw std::runtime_error("put the asset beside the look file and give its name");
    auto file = asset_path(path).parent_path() / asset_path(name);
    std::error_code error;
    if (path.empty() || !std::filesystem::exists(std::filesystem::symlink_status(file, error)))
        for (auto &art : packed)
            if (name == art.name)
                return std::vector<uint8_t>(art.data, art.data + art.size);
    if (path.empty())
        throw std::runtime_error("put the asset beside the look file and give its name");
    if (std::filesystem::is_symlink(file))
        throw std::runtime_error("use a file in the look folder");
    return asset_bytes(asset_name(file), 8388608);
}

inline Look design(Json j, const std::string &path, const Json &input, int dye)
{
    variables(j, input);
    auto look = j.checked([&] { return read_look(j, dye); });
    auto &pass = j["shader"];
    if (pass) {
        if (pass.kind != Json::Map || pass.map.empty())
            throw std::runtime_error("give the shader a colour matrix or wave");
        auto &p = look.shader;
        for (auto &[key, v] : pass.map) {
            auto row = key == "red" ? &p.red : key == "green" ? &p.green : key == "blue" ? &p.blue :
                       key == "wave" ? &p.wave : key == "gain" ? &p.gain : nullptr;
            if (!row || v.list.size() != 4)
                throw std::runtime_error("shader rows are red, green, blue, wave and gain, four numbers each");
            float bound = key == "wave" ? 100.f : 4.f;
            for (unsigned i = 0; i < 4; ++i)
                (*row)[i] = v.list[i].num(0, -bound, bound);
        }
        p.strength = 1;
    }
    if (j["model"]) {
        if (j["image"] || j["parts"] || j["paint"])
            throw std::runtime_error("put a model in a separate layer");
        Glb{}.load(look, local_asset(path, j["model"].text), 100, look.on.still());
    }
    if (j["image"]) {
        auto bytes = local_asset(path, j["image"].text);
        look.image = Texture::decode(bytes.data(), unsigned(bytes.size()));
        look.frames = unsigned(j["frames"].num(1, 1, 256));
        look.fps = j["fps"].num(12, 1, 60);
        if (j["frames"].number != std::floor(j["frames"].number) || look.image.w % look.frames)
            throw std::runtime_error("frame count must divide the sheet width");
        for (size_t i = 0; i < look.image.rgba.size(); i += 4)
            for (int k = 0; k < 3; ++k)
                look.image.rgba[i + k] = uint8_t((look.image.rgba[i + k] * look.image.rgba[i + 3] + 127) / 255);
        look.reach = std::max(look.reach, 7.f);
    }
    j["keys"].checked([&] { animate_look(look, j["keys"]); });
    if (j["model"] && j["keys"])
        Glb::shadow(look);
    if (auto &effect = j["effect"]; effect) {
        if (effect.kind != Json::Map || effect["duration"].kind != Json::Number)
            throw std::runtime_error("give effect.duration in seconds");
        look.duration = effect["duration"].num(0, .25f, 30);
        if (look.animation.duration > look.duration)
            throw std::runtime_error("the effect ends before its last key");
        look.impact = effect["impact"].num(0, 0, look.duration);
        look.stars = effect["stars"].num(0, 0, 1) != 0;
    }
    return look;
}

inline Look design_file(const std::string &path, const Json &values = {}, int dye = -1)
{
    auto bytes = asset_bytes(path, 65536);
    auto j = Json::parse(std::string(bytes.begin(), bytes.end()));
    return j.checked([&] { return design(std::move(j), path, values, dye); });
}
} // namespace face
