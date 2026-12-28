// SPDX-License-Identifier: GPL-2.0-or-later
// Bounded glTF 2 binary reader. All references stay inside the supplied bytes.
#pragma once
#include "look.h"
#include "texture.h"

namespace face
{
class Glb
{
    const uint8_t *bin = nullptr;
    size_t length = 0;
    Json root;
    unsigned visited = 0, triangles = 0, vertices = 0;
    std::vector<bool> used;

    std::map<unsigned, Texture> decoded;
    const Texture *texture(const Json &ref)
    {
        if (!ref)
            return nullptr;
        need(integer(ref["texCoord"]) == 0, "use the first UV set");
        auto &source = item(root["textures"], ref["index"])["source"];
        auto &image = item(root["images"], source);
        unsigned i = integer(source);
        if (auto it = decoded.find(i); it != decoded.end())
            return &it->second;
        need(decoded.size() < 8 && !image["uri"], "embed up to eight textures in the model");
        auto &view = item(root["bufferViews"], image["bufferView"]);
        unsigned start = integer(view["byteOffset"]), bytes = integer(view["byteLength"]);
        need(integer(view["buffer"], 1) == 0 && bytes && start + bytes <= length, "texture outside the model");
        auto t = Texture::decode(bin + start, bytes);
        size_t total = t.rgba.size();
        for (auto &entry : decoded)
            total += entry.second.rgba.size();
        need(total <= 32 * 1024 * 1024, "use at most eight million texture pixels");
        return &decoded.emplace(i, std::move(t)).first->second;
    }

    static void need(bool ok, const char *why)
    {
        if (!ok)
            throw std::runtime_error(why);
    }
    static uint32_t word(const uint8_t *p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
    static unsigned integer(const Json &v, unsigned def = 0)
    {
        if (!v)
            return def;
        need(v.kind == Json::Number && v.number >= 0 && v.number <= 16777216 && v.number == std::floor(v.number),
             "expected a whole number in the model");
        return unsigned(v.number);
    }
    static const Json &item(const Json &list, unsigned i)
    {
        need(i < list.list.size(), "missing item in the model");
        return list.list[i];
    }
    static const Json &item(const Json &list, const Json &key)
    {
        need(key.kind == Json::Number, "missing model index");
        return item(list, integer(key));
    }
    static float number(const Json &list, unsigned i, float def, float low, float high)
    {
        if (!list)
            return def;
        auto &v = item(list, i);
        need(v.kind == Json::Number, "a model coordinate must be a number");
        return v.num(def, low, high);
    }
    struct Access {
        const uint8_t *start;
        unsigned count, stride, bytes;
        float component(unsigned i, unsigned k) const
        {
            uint32_t bits = word(start + i * stride + 4 * k);
            float value;
            std::memcpy(&value, &bits, 4);
            need(std::isfinite(value) && std::abs(value) <= 10000, "invalid model coordinate");
            return value;
        }
        Point point(unsigned i) const { return {component(i, 0), component(i, 1), component(i, 2)}; }
        unsigned index(unsigned i) const
        {
            auto p = start + i * stride;
            return bytes == 4 ? word(p) : bytes == 2 ? unsigned(p[0]) + 256 * unsigned(p[1]) : p[0];
        }
    };
    Access data(const Json &key, unsigned components, bool times = false) const
    {
        auto &a = item(root["accessors"], key);
        auto &v = item(root["bufferViews"], a["bufferView"]);
        need(integer(v["buffer"], 1) == 0 && !a["sparse"] && !a["normalized"].number, "use a packed GLB without sparse data");
        unsigned kind = integer(a["componentType"]), size = 4;
        if (times) {
            need(kind == 5126 && a["type"].text == "SCALAR", "use float animation times");
        } else if (components == 1) {
            need(a["type"].text == "SCALAR" && (kind == 5121 || kind == 5123 || kind == 5125), "use unsigned triangle indices");
            size = kind == 5121 ? 1 : kind == 5123 ? 2 : 4;
        } else {
            need(a["type"].text == (components == 2 ? "VEC2" : components == 3 ? "VEC3" : "VEC4") && kind == 5126,
                 "use float attributes with the correct vector size");
        }
        auto offset = integer(v["byteOffset"]), len = integer(v["byteLength"]), skip = integer(a["byteOffset"]);
        auto count = integer(a["count"]), stride = integer(v["byteStride"], size * components);
        need(count && count <= 300000 && stride >= size * components && stride <= 252 && stride % size == 0 && offset + len <= length &&
                 skip + (count - 1) * stride + size * components <= len,
             "model data outside its buffer");
        return {bin + offset + skip, count, stride, size};
    }

    struct Transform {
        Point x{1, 0, 0}, y{0, 1, 0}, z{0, 0, 1}, origin;
        Point apply(Point p) const { return x * p.x + y * p.y + z * p.z; }
        Transform child(const Json &node) const
        {
            auto &matrix = node["matrix"];
            auto vec = [](const Json &a, unsigned i, float fallback) {
                auto get = [&](unsigned k) { return number(a, i + k, fallback, -10000, 10000); };
                return Point{get(0), get(1), get(2)};
            };
            Transform m;
            if (matrix) {
                need(matrix.list.size() == 16 && !node["rotation"] && !node["scale"] && !node["translation"], "invalid node matrix");
                m = {vec(matrix, 0, 0), vec(matrix, 4, 0), vec(matrix, 8, 0), vec(matrix, 12, 0)};
            } else {
                auto &q = node["rotation"];
                Turn turn{number(q, 3, 1, -1, 1), number(q, 0, 0, -1, 1), number(q, 1, 0, -1, 1), number(q, 2, 0, -1, 1)};
                need(std::abs(turn.w * turn.w + turn.x * turn.x + turn.y * turn.y + turn.z * turn.z - 1) < .001f,
                     "invalid node rotation");
                auto scale = vec(node["scale"], 0, 1);
                m = {turn * Point{scale.x, 0, 0}, turn * Point{0, scale.y, 0}, turn * Point{0, 0, scale.z},
                     vec(node["translation"], 0, 0)};
            }
            Transform out{apply(m.x), apply(m.y), apply(m.z), origin + apply(m.origin)};
            for (auto p : {out.x, out.y, out.z, out.origin})
                need(p.length() < 1e5f, "model transform is too large");
            return out;
        }
    };

    void primitive(Look &look, const Json &part, const Transform &matrix)
    {
        need(integer(part["mode"], 4) == 4 && !part["targets"], "use a triangle mesh without morph targets");
        auto &attributes = part["attributes"];
        auto positions = data(attributes["POSITION"], 3);
        auto normals = attributes["NORMAL"] ? data(attributes["NORMAL"], 3) : Access{};
        auto indices = part["indices"] ? data(part["indices"], 1) : Access{};
        auto n = indices.count ? indices.count : positions.count;
        need(n % 3 == 0 && (!normals.count || positions.count == normals.count), "incomplete triangles or normals");
        vertices += positions.count;
        triangles += n / 3;
        need(vertices <= 60000 && triangles <= 100000, "use at most 60000 vertices and 100000 triangles");
        Json empty;
        auto &material = part["material"] ? item(root["materials"], part["material"]) : empty;
        auto &pbr = material["pbrMetallicRoughness"];
        auto albedo = texture(pbr["baseColorTexture"]), rough = texture(pbr["metallicRoughnessTexture"]),
             occlusion = texture(material["occlusionTexture"]), emission = texture(material["emissiveTexture"]),
             bump = texture(material["normalTexture"]);
        bool mapped = albedo || rough || occlusion || emission || bump;
        auto uv = mapped ? data(attributes["TEXCOORD_0"], 2) : Access{};
        auto tangents = bump ? data(attributes["TANGENT"], 4) : Access{};
        need(!mapped || uv.count == positions.count, "give each vertex texture coordinates");
        need(!bump || (normals.count && tangents.count == positions.count), "normal maps need tangents and normals");
        auto &base = pbr["baseColorFactor"];
        auto &mode = material["alphaMode"].text;
        const bool clear = mode == "BLEND" || mode == "MASK", maskMode = mode == "MASK";
        const float strength = material["occlusionTexture"]["strength"].num(1, 0, 1);
        const float baseFactor[4] = {number(base, 0, 1, 0, 1), number(base, 1, 1, 0, 1), number(base, 2, 1, 0, 1),
                                     number(base, 3, 1, 0, 1)};
        auto &emissive = material["emissiveFactor"];
        const float emitFactor[3] = {number(emissive, 0, 0, 0, 1), number(emissive, 1, 0, 0, 1), number(emissive, 2, 0, 0, 1)};
        const float alphaCutoff = maskMode ? material["alphaCutoff"].num(.5f, 0, 1) : 0.f;
        const float roughFactor = pbr["roughnessFactor"].num(1, 0, 1), metalFactor = pbr["metallicFactor"].num(1, 0, 1);
        const float normalScale = bump ? material["normalTexture"]["scale"].num(1, 0, 8) : 1.f;
        const Point still = look.on.still();
        const Point nx = matrix.y.cross(matrix.z), ny = matrix.z.cross(matrix.x), nz = matrix.x.cross(matrix.y);
        const bool uniformColor = !albedo && !occlusion && !emission;
        uint32_t flatColor = 0;
        float flatGlow = 0;
        if (uniformColor) {
            float opacity = clear ? baseFactor[3] : 1.f;
            if (maskMode)
                opacity = opacity < alphaCutoff ? 0.f : 1.f;
            flatColor = uint32_t(255 * opacity + .5f) << 24;
            for (unsigned k = 0; k < 3; ++k) {
                flatGlow = std::max(flatGlow, emitFactor[k]);
                float c = std::min(1.f, baseFactor[k] + emitFactor[k]);
                flatColor |= uint32_t(std::pow(c, 1.f / 2.2f) * 255 + .5f) << (k * 8);
            }
        }
        Mesh mesh;
        mesh.vertices.reserve(positions.count);
        mesh.indices.reserve(n);
        float det = matrix.x.dot(nx);
        need(std::abs(det) > 1e-15f, "flat model transform");
        const float normalSign = det < 0 ? -1.f : 1.f;
        for (unsigned i = 0; i < positions.count; ++i) {
            auto p = matrix.origin + matrix.apply(positions.point(i));
            float d = (p - still).length();
            need(d <= 60, "model must fit within 60 cm of its anchor");
            look.reach = std::max(look.reach, d);
            float u = 0, vcoord = 0;
            if (mapped) {
                u = uv.component(i, 0);
                vcoord = uv.component(i, 1);
            }
            auto sample = [&](const Texture *map) {
                return map ? map->sample(u, vcoord) : std::array<float, 4>{1, 1, 1, 1};
            };
            uint32_t color = flatColor;
            float glow = flatGlow;
            if (!uniformColor) {
                auto rgb = sample(albedo), lit = sample(emission);
                float ao = occlusion ? 1 + strength * (sample(occlusion)[0] - 1) : 1.f;
                float opacity = clear ? baseFactor[3] * rgb[3] : 1.f;
                if (maskMode)
                    opacity = opacity < alphaCutoff ? 0.f : 1.f;
                color = uint32_t(255 * opacity + .5f) << 24;
                glow = 0;
                for (unsigned k = 0; k < 3; ++k) {
                    float emit = emitFactor[k] * (emission ? std::pow(lit[k], 2.2f) : 1.f);
                    glow = std::max(glow, emit);
                    float c = std::min(1.f, baseFactor[k] * (albedo ? std::pow(rgb[k], 2.2f) : 1.f) * ao + emit);
                    color |= uint32_t(std::pow(c, 1.f / 2.2f) * 255 + .5f) << (k * 8);
                }
            }
            auto mr = rough ? rough->sample(u, vcoord) : std::array<float, 4>{1, 1, 1, 1};
            float shine = 1 - roughFactor * mr[1];
            float metal = metalFactor * mr[2];
            Point normal;
            if (normals.count) {
                auto v = normals.point(i);
                if (bump) {
                    auto t = tangents.point(i);
                    auto b = v.cross(t) * tangents.component(i, 3);
                    auto map = bump->sample(u, vcoord);
                    v = (t * (2 * map[0] - 1) + b * (2 * map[1] - 1)) * normalScale + v * (2 * map[2] - 1);
                }
                normal = nx * v.x + ny * v.y + nz * v.z;
                float len = normal.length();
                need(std::isfinite(len) && len > 0, "empty model normal");
                normal = normal * (normalSign / len);
            }
            mesh.vertices.push_back({p, normal, color, shine, metal, glow});
        }
        for (unsigned i = 0; i < n; ++i) {
            auto k = indices.count ? indices.index(i) : i;
            need(k < positions.count, "triangle refers to a missing vertex");
            mesh.indices.push_back(k);
            if (det < 0 && i % 3 == 2)
                std::swap(mesh.indices[i], mesh.indices[i - 1]);
        }
        if (!normals.count)
            soften(mesh);
        auto &to = clear ? look.clear : look.solid;
        auto start = uint32_t(to.vertices.size());
        to.vertices.reserve(to.vertices.size() + mesh.vertices.size());
        to.vertices.insert(to.vertices.end(), mesh.vertices.begin(), mesh.vertices.end());
        to.indices.reserve(to.indices.size() + mesh.indices.size());
        for (auto i : mesh.indices)
            to.indices.push_back(start + i);
    }

    void animate(Look &look, const Json &roots, float units)
    {
        if (root["animations"].list.empty())
            return;
        auto &clip = root["animations"].list.front();
        auto &a = look.animation;
        need(roots.list.size() == 1, "group animated parts under one root");
        auto &parent = item(root["nodes"], roots.list.front());
        need(!parent["matrix"] && !parent["translation"] && !parent["scale"] && !parent["rotation"],
             "apply the root transform before exporting animation");
        float reach = 0, size = 1;
        for (auto &channel : clip["channels"].list) {
            auto &target = channel["target"];
            need(integer(target["node"], UINT32_MAX) == integer(roots.list.front()), "animate the root node only");
            auto &path = target["path"].text;
            need(path == "translation" || path == "rotation" || path == "scale", "use rigid node animation");
            auto &sampler = item(clip["samplers"], channel["sampler"]);
            auto &kind = sampler["interpolation"].text;
            need(kind.empty() || kind == "LINEAR" || kind == "STEP", "use linear or step keyframes");
            auto times = data(sampler["input"], 1, true);
            auto values = data(sampler["output"], path == "rotation" ? 4 : 3);
            auto &track = path == "translation" ? a.translation : path == "rotation" ? a.rotation : a.scale;
            need(track.keys.empty() && times.count == values.count && times.count <= 1024, "use up to 1024 keys per channel");
            track.step = kind == "STEP";
            for (unsigned i = 0; i < times.count; ++i) {
                Key k{times.component(i, 0), values.point(i)};
                need(k.seconds >= 0 && (!i || k.seconds > track.keys.back().seconds), "animation times must increase");
                if (path == "rotation") {
                    k.w = values.component(i, 3);
                    need(std::abs(k.value.dot(k.value) + k.w * k.w - 1) < .001f, "invalid key rotation");
                } else if (path == "translation") {
                    k.value = k.value * units;
                    reach = std::max(reach, k.value.length());
                } else {
                    need(k.value.x > 0 && k.value.x == k.value.y && k.value.y == k.value.z, "use uniform positive scale");
                    size = std::max(size, k.value.x);
                }
                track.keys.push_back(k);
                a.duration = std::max(a.duration, k.seconds);
            }
        }
        look.reach = look.reach * size + reach;
        need(a.duration > 0 && look.reach <= 60, "keep the animation within 60 cm and give it a duration");
    }

    void node(Look &look, const Json &key, const Transform &parent, unsigned depth)
    {
        auto &v = item(root["nodes"], key);
        auto i = integer(key);
        need(depth < 24 && ++visited <= 256 && !used[i], "too many nodes or a repeated node");
        used[i] = true;
        need(!v["skin"], "export a rigid model without a skin");
        auto matrix = parent.child(v);
        if (v["mesh"]) {
            auto &mesh = item(root["meshes"], v["mesh"]);
            for (auto &part : mesh["primitives"].list)
                primitive(look, part, matrix);
        }
        for (auto &child : v["children"].list)
            node(look, child, matrix, depth + 1);
    }

  public:
    // Bake a soft contact shadow onto the skin. Project from the same upper left light as the shader.
    // A bounded mask keeps the work linear even for a mesh with many overlapping triangles.
    static void shadow(Look &look)
    {
        auto &paint = look.paint[0];
        paint.rgba.clear();
        auto &a = look.animation;
        if (!a.still())
            return;
        // Where its keys put it, as the shader does.
        const Point still = look.on.still(), move = a.translation.keys.empty() ? Point{} : a.translation.keys.front().value;
        const float size = a.scale.keys.empty() ? 1 : a.scale.keys.front().value.x;
        Turn turn;
        if (!a.rotation.keys.empty()) {
            auto &k = a.rotation.keys.front();
            turn = {k.w, k.value.x, k.value.y, k.value.z};
        }
        constexpr int width = 128, height = 96;
        std::array<float, width * height> mask{}, temp{};
        bool any = false;
        for (auto mesh : {&look.solid, &look.clear})
            for (auto &vertex : mesh->vertices) {
                auto p = a.duration ? still + move + turn * (vertex.at - still) * size : vertex.at;
                float distance = std::clamp(p.z - 4.f, 0.f, 4.f);
                if (p.z < 0 || p.y > 10)
                    continue;
                auto uv = Canvas::place(flat(p + Point{.3f, -.45f, 0} * distance));
                int x = int(uv.x * width), y = int(uv.y * height);
                if (x < 0 || x >= width || y < 0 || y >= height)
                    continue;
                auto &v = mask[y * width + x];
                v = std::max(v, float(vertex.color >> 24) / 255);
                any = true;
            }
        if (!any)
            return;
        for (int pass = 0; pass < 2; ++pass) {
            for (int y = 0; y < height; ++y) {
                const int row = y * width;
                for (int x = 0; x < width; ++x) {
                    float sum = 0;
                    for (int j = -2; j <= 2; ++j)
                        if (int kx = x + j; kx >= 0 && kx < width)
                            sum += mask[row + kx] * float(3 - std::abs(j));
                    temp[row + x] = sum * (1.f / 9.f);
                }
            }
            for (int y = 0; y < height; ++y)
                for (int x = 0; x < width; ++x) {
                    float sum = 0;
                    for (int j = -2; j <= 2; ++j)
                        if (int ky = y + j; ky >= 0 && ky < height)
                            sum += temp[ky * width + x] * float(3 - std::abs(j));
                    mask[y * width + x] = sum * (1.f / 9.f);
                }
        }
        paint.rgba.resize(size_t(paint.w) * paint.h * 4);
        std::array<uint8_t, width> alpha{};
        for (int y = 0; y < paint.h; ++y) {
            const int sy = y * height / paint.h;
            if (!y || sy != (y - 1) * height / paint.h)
                for (int x = 0; x < width; ++x)
                    alpha[x] = uint8_t(65 * mask[sy * width + x]);
            auto dst = paint.rgba.data() + size_t(y) * paint.w * 4;
            for (int x = 0; x < paint.w; ++x, dst += 4) {
                dst[0] = 77;
                dst[1] = 51;
                dst[2] = 71;
                dst[3] = alpha[x * width / paint.w];
            }
        }
    }

    void load(Look &look, const std::vector<uint8_t> &file, float scale, Point at)
    {
        *this = {};
        auto p = file.data();
        need(file.size() >= 32 && file.size() <= 8 * 1024 * 1024 && word(p) == 0x46546c67 && word(p + 4) == 2 &&
                 word(p + 8) == file.size() && word(p + 16) == 0x4e4f534a,
             "expected a GLB 2 file up to 8 MiB");
        unsigned n = word(p + 12);
        need(n <= 512 * 1024 && n % 4 == 0 && n + 28 <= file.size() && word(p + 24 + n) == 0x004e4942,
             "expected JSON up to 512 KiB and one binary chunk");
        length = word(p + 20 + n);
        bin = p + 28 + n;
        need(length == file.size() - 28 - n, "wrong GLB chunk size");
        root = Json::parse(std::string(reinterpret_cast<const char *>(p + 20), n));
        auto &buffer = item(root["buffers"], 0u);
        need(root["asset"]["version"].text == "2.0" && root["buffers"].list.size() == 1 && !buffer["uri"] &&
                 root["extensionsRequired"].list.empty(),
             "export a self-contained GLB 2 without required extensions");
        auto bytes = integer(buffer["byteLength"]);
        need(bytes <= length && length - bytes <= 3, "wrong model buffer size");
        length = bytes;
        used.assign(root["nodes"].list.size(), false);
        Transform pose{{scale, 0, 0}, {0, scale, 0}, {0, 0, scale}, at};
        auto &roots = item(root["scenes"], integer(root["scene"]))["nodes"];
        for (auto &key : roots.list)
            node(look, key, pose, 0);
        animate(look, roots, scale);
        need(vertices && look.reach > 0, "no triangles in the active scene");
        shadow(look);
    }
};
} // namespace face
