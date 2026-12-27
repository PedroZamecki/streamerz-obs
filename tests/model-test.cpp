// SPDX-License-Identifier: GPL-2.0-or-later
#include "design.h"
#include <cstdio>
#include <cstdlib>
using namespace face;

static void require(bool ok, const char *why)
{
    if (!ok) {
        std::fprintf(stderr, "Failed: %s\n", why);
        std::exit(1);
    }
}

static std::vector<uint8_t> model(std::string nodes = R"([{"mesh":0,"translation":[0,1e-2,0]}])")
{
    std::string json = R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":42}],
    "bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":6}],
    "accessors":[{"bufferView":0,"count":3,"type":"VEC3","componentType":5126},
                 {"bufferView":1,"count":3,"type":"SCALAR","componentType":5123}],
    "materials":[{"pbrMetallicRoughness":{"baseColorFactor":[1,0,0,0.5],"roughnessFactor":0.3},"alphaMode":"BLEND"}],
    "meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1,"material":0}]}],
    "scenes":[{"nodes":[0]}],"nodes":)" + nodes + "}";
    while (json.size() % 4)
        json += " ";
    std::vector<uint8_t> bytes;
    auto word = [&](uint32_t v) {
        for (unsigned i = 0; i < 4; ++i)
            bytes.push_back(uint8_t(v >> (8 * i)));
    };
    word(0x46546c67);
    word(2);
    word(uint32_t(28 + json.size() + 44));
    word(uint32_t(json.size()));
    word(0x4e4f534a);
    bytes.insert(bytes.end(), json.begin(), json.end());
    word(44);
    word(0x004e4942);
    float points[] = {0, 0, 0, .01f, 0, 0, 0, .01f, 0};
    auto begin = reinterpret_cast<const uint8_t *>(points);
    bytes.insert(bytes.end(), begin, begin + sizeof(points));
    word(1 << 16);
    word(2);
    return bytes;
}

static bool accepted(const std::vector<uint8_t> &bytes)
{
    try {
        Look look;
        Glb{}.load(look, bytes, 100, {});
        return true;
    } catch (const std::runtime_error &) {
        return false;
    }
}

int main()
{
    Channel keys{{{0, {0, 0, 0}, 1}, {1, {0, 0, 1}, 0}}};
    auto middle = keys.at(.5f, true);
    require(std::abs(middle.value.z - .70710678f) < .0001f, "interpolate rigid rotations on the short arc");
    keys.step = true;
    require(keys.at(.8f).value.z == 0 && keys.at(1).value.z == 1, "step at the key");
    auto authored = design(Json::parse(R"({"variables":{"ink":{"default":"#112233"}}, "parts":[
        {"shape":"ball","color":"$ink"}],"keys":[{"seconds":0},{"seconds":1,"move":[0,2,0]}]})"),
        {}, Json::parse(R"({"ink":"#ff0000"})"), -1);
    require(authored.solid.vertices.front().color == 0xff0000ff && authored.animation.translation.at(.25f).value.y == .5f,
            "a colour sent with a layer and a position between keys");
    for (auto bad : {R"({"image":"../outside.png"})", R"({"shader":{"source":"loop"}})", R"({"shader":{"wave":[0,1,2]}})",
                     R"({"parts":[{"shape":"ball","color":"$missing"}]})", R"({"tone":{"gray":1},"keys":[{"seconds":1}]})"}) {
        bool refused = false;
        try {
            design(Json::parse(bad), "look.json", {}, -1);
        } catch (const std::runtime_error &) {
            refused = true;
        }
        require(refused, "refuse a broken design");
    }
    try {
        design(Json::parse("{\n\"parts\":[\n{\"shape\":\"missing\"}]}"), {}, {}, -1);
        require(false, "refuse a missing shape");
    } catch (const std::runtime_error &e) {
        require(std::string(e.what()).find("line 3:") == 0, "show the line of the broken part");
    }
    require(!design(Json::parse(R"({"model":"brass.glb"})"), {}, {}, -1).solid.vertices.empty() &&
                design(Json::parse(R"({"image":"lynx.png"})"), "/nowhere/look.json", {}, -1).image.w == 900,
            "a look of the gallery brings its files");
    // The shadow is under the model where it was put, and one that moves or is off the skin has none.
    auto dark = [](const char *keys) {
        auto l = design(Json::parse(std::string(R"({"model":"brass.glb","on":"eyes","keys":)") + keys + "}"), {}, {}, -1);
        auto &c = l.paint[0];
        float sum = 0, down = 0;
        for (size_t i = 0; i < c.rgba.size(); i += 4) {
            sum += c.rgba[i + 3];
            down += c.rgba[i + 3] * float(i / 4 / size_t(c.w)) / float(c.h);
        }
        return std::pair{sum, sum > 0 ? down / sum : 0};
    };
    auto put = dark(R"([{"seconds":0},{"seconds":1}])"), lower = dark(R"([{"seconds":0,"move":[0,-3,0]},{"seconds":1,"move":[0,-3,0]}])");
    require(put.first > 0 && lower.first > 0 && lower.second > put.second + .03f, "the shadow goes with the model");
    require(!dark(R"([{"seconds":0,"move":[0,30,0]},{"seconds":1,"move":[0,30,0]}])").first &&
                !dark(R"([{"seconds":0},{"seconds":1,"move":[0,2,0]}])").first,
            "no shadow left behind");
    auto bytes = model();
    Look look;
    Glb{}.load(look, bytes, 100, {});
    require(look.solid.vertices.empty() && look.clear.vertices.size() == 3, "one transparent triangle");
    auto &v = look.clear.vertices[1];
    require(v.color == 0x800000ffu && v.normal.z > .99f && v.shine > .69f && v.at.y == 1 && v.at.x == 1,
            "base colour, normals, roughness and metres");
    require(!accepted(model(R"([{"mesh":0,"children":[0]}])")), "refuse loops");
    auto bad = bytes;
    bad[bad.size() - 4] = 3;
    require(!accepted(bad), "refuse a missing vertex");
    while (!bad.empty()) {
        bad.pop_back();
        require(!accepted(bad), "refuse every truncation");
    }
    for (size_t i = 0; i < bytes.size(); ++i)
        for (uint8_t value : {0, 1, 34, 255}) {
            bad = bytes;
            bad[i] = value;
            accepted(bad);
        }
    std::printf("Tried %zu mutations and %zu truncations\n", 4 * bytes.size(), bytes.size());
}
