// SPDX-License-Identifier: GPL-2.0-or-later
// A look, read from its file (docs/LOOKS.md) and made ready to draw. No graphics card needed here.
#pragma once
#include "canvas.h"
#include "animation.h"
#include "texture.h"
#include "json.h"
#include <cstring>

namespace face
{
// Places on the face by name. A side is the one to the right of the picture; `mirror` adds the other.
struct Place {
    const char *name;
    std::vector<unsigned> of;
};
inline const std::vector<Place> &places()
{
    static const std::vector<Place> all = {
        {"forehead", {10}},  {"brows", {9}},        {"eyes", {168}},     {"eye", {386, 374, 263, 362}}, {"nose", {1}},
        {"lip", {164}},      {"mouth", {13, 14}},   {"chin", {152}},     {"cheek", {425}},              {"ear", {454}},
        {"temple", {356}},   {"brow", {334}},       {"corner", {291}},   {"jaw", {397}}};
    return all;
}
struct Anchor {
    std::vector<unsigned> of{168};
    static unsigned other(unsigned i)
    {
        auto p = canonical(i);
        unsigned best = i;
        float pulled = 1e9f;
        for (unsigned k = 0; k < mesh_points; ++k) {
            auto q = canonical(k) - Point{-p.x, p.y, p.z};
            if (q.length() < pulled) {
                pulled = q.length();
                best = k;
            }
        }
        return best;
    }
    Anchor mirrored() const
    {
        Anchor out{{}};
        for (auto i : of)
            out.of.push_back(other(i));
        return out;
    }
    template <typename At> Point mean(At &&at) const
    {
        Point sum;
        for (auto i : of)
            sum = sum + at(i) * (1.f / float(of.size()));
        return sum;
    }
    Point still() const { return mean([](unsigned i) { return canonical(i); }); }
    static Anchor read(const Json &j, const char *def)
    {
        if (j.kind == Json::Number)
            return {{unsigned(j.num(0, 0, mesh_points - 1))}};
        std::string name = j ? j.text : def;
        for (auto &p : places())
            if (name == p.name)
                return {p.of};
        throw std::runtime_error("an unknown place on the face");
    }
};

struct Bend {
    Anchor at;
    float rx, ry, size, mx, my;
    int when;
};
enum Kind { Heart, Star, Spark, Bubble, Snow, Drop, Confetti, Note, Flower, Kisses, Rainbow, Fire, Kinds };
constexpr const char *kinds[] = {"heart", "star",   "sparkle", "bubble", "snow", "tear",
                                 "confetti", "note", "flower", "kiss",  "rainbow", "fire"};
struct Magic {
    Kind what;
    Anchor from;
    bool mirror;
    int when;
    float rate, size, speed, life, spread, fall, angle, area; // the last: how wide a place it comes from
    std::vector<uint32_t> colors;
};
struct Tone {
    float gray = 0, warm = 0, contrast = 0, bright = 0, edge = 0;
    explicit operator bool() const { return gray || warm || contrast || bright || edge; }
};

// What happens to all that isn't a person.
struct Backdrop {
    float clear = 0, blur = 0, dim = 0, gray = 0;
    explicit operator bool() const { return clear > 0 || blur > 0 || dim > 0 || gray > 0; }
    // Of two, the stronger.
    Backdrop with(const Backdrop &o, float k) const
    {
        return {std::max(clear, o.clear * k), std::max(blur, o.blur * k), std::max(dim, o.dim * k), std::max(gray, o.gray * k)};
    }
};

// What a person changes on a look.
struct Options {
    float size = 1, x = 0, y = 0, angle = 0, opacity = 1;
    int dye = -1; // red in the lowest byte, or as drawn
};

// One bounded full-frame pass. Author input is data, never driver source.
struct PixelPass {
    std::array<float, 4> red{1,0,0,0}, green{0,1,0,0}, blue{0,0,1,0}, wave{}, gain{};
    float strength = 0;
    explicit operator bool() const { return strength > 0; }
};
struct Look {
    PixelPass shader;
    Texture image;
    unsigned frames = 1;
    float fps = 12;
    std::string id, group;
    int when = -1;
    Anchor on;
    bool fit = false;
    Mesh solid, clear;
    Animation animation;
    float duration = 0, impact = 0;
    bool stars = false;
    float reach = 0; // the farthest of them from the anchor
    std::array<Canvas, 3> paint{Canvas(2), Canvas(4), Canvas(2)}; // tint, cover, soften
    std::vector<Bend> bends;
    std::vector<Magic> magic;
    Tone tone;
    Backdrop behind;
    bool dyes = false;

    bool expressions() const
    {
        bool any = when >= 0;
        for (auto &b : bends)
            any |= b.when >= 0;
        for (auto &m : magic)
            any |= m.when >= 0;
        return any;
    }
};

class Reader
{
    const Json &j;
    int dye;
    Look &look;

    static uint32_t color(const Json &j, uint32_t def)
    {
        if (!j)
            return def;
        unsigned v = 0;
        if (j.text.size() != 7 || j.text[0] != '#')
            throw std::runtime_error("a colour is written #rrggbb");
        for (char c : j.text.substr(1)) {
            int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0)
                throw std::runtime_error("a colour is written #rrggbb");
            v = v * 16 + unsigned(d);
        }
        return (v >> 16) | (v & 0xff00) | (v & 255) << 16;
    }
    static uint32_t blend(uint32_t a, uint32_t b, float t)
    {
        uint32_t out = 0;
        for (int s : {0, 8, 16})
            out |= uint32_t(float(a >> s & 255) * (1 - t) + float(b >> s & 255) * t + .5f) << s;
        return out;
    }
    static Point point(const Json &j, Point def, float most = 40)
    {
        if (!j)
            return def;
        if (j.kind == Json::Number) {
            float v = j.num(0, -most, most);
            return {v, v, v};
        }
        if (j.list.size() < 2 || j.list.size() > 3)
            throw std::runtime_error("a point has two or three numbers");
        return {j.list[0].num(0, -most, most), j.list[1].num(0, -most, most), j.list.size() > 2 ? j.list[2].num(0, -most, most) : 0};
    }
    static std::vector<Point> line(const Json &j, bool closed, int round)
    {
        if (j.list.size() < 2 || j.list.size() > 96)
            throw std::runtime_error("a line has 2 to 96 points");
        std::vector<Point> out;
        for (auto &p : j.list)
            out.push_back(point(p, {}));
        return curve(out, closed, round);
    }
    static int when(const Json &j)
    {
        if (!j)
            return -1;
        for (int i = 0; i < Count; ++i)
            if (j.text == names[i])
                return i;
        throw std::runtime_error("an unknown expression");
    }
    uint32_t dyed(const Json &j, uint32_t c, uint32_t main)
    {
        if (!j["dye"].num(0, 0, 1))
            return c;
        look.dyes = true;
        if (dye < 0)
            return c;
        // Keeps how light this colour is next to the main one.
        float a = 0, b = 0;
        for (int s : {0, 8, 16}) {
            a += float(c >> s & 255) + 1;
            b += float(main >> s & 255) + 1;
        }
        float k = a / b;
        return k > 1 ? blend(uint32_t(dye), 0xffffff, std::min(1.f, (k - 1) * .5f)) : blend(0, uint32_t(dye), k);
    }

    void part(const Json &j)
    {
        Mesh m;
        auto shape = j["shape"].text;
        int round = int(j["round"].num(6, 0, 16));
        if (shape == "ball") {
            ball(m, point(j["size"], {1, 1, 1}), 28);
        } else if (shape == "lathe") {
            lathe(m, line(j["line"], false, round), 56);
        } else if (shape == "tube") {
            bool closed = j["closed"].num(0, 0, 1) > 0;
            std::vector<float> radius;
            for (auto &r : j["radius"].list)
                radius.push_back(r.num(0, 0, 10));
            if (radius.empty())
                radius.push_back(j["radius"].num(.3f, .01f, 10));
            tube(m, line(j["line"], closed, round), radius, closed, j["flat"].num(1, .05f, 4), 14);
        } else if (shape == "plate") {
            auto outline = line(j["line"], true, round);
            Point middle;
            for (auto p : outline)
                middle = middle + p * (1.f / float(outline.size()));
            plate(m, outline, point(j["centre"], middle), j["thick"].num(.3f, .02f, 10), j["puff"].num(0, -5, 10));
        } else {
            throw std::runtime_error("an unknown shape");
        }
        float low = 1e9f, high = -1e9f;
        for (auto &v : m.vertices) {
            low = std::min(low, v.at.y);
            high = std::max(high, v.at.y);
        }
        auto main = color(j["color"], 0xffffff), top = dyed(j, color(j["to"], main), main);
        main = dyed(j, main, main);
        float shine = j["shine"].num(.3f, 0, 1), metal = j["metal"].num(0, 0, 1), glow = j["glow"].num(0, 0, 1),
              fuzz = j["fuzz"].num(0, 0, 1), sway = j["sway"].num(0, -3, 3), alpha = j["clear"].num(1, 0, 1),
              around = j["around"].num(1, 1, 48), out = j["out"].num(0, -20, 20), bent = j["curve"].num(0, -200, 200),
              lift = j["lift"].num(0, -200, 200);
        for (auto &v : m.vertices) {
            float t = (v.at.y - low) / std::max(high - low, 1e-4f);
            v.color = blend(main, top, t) | uint32_t(alpha * 255 + .5f) << 24;
            v.shine = fuzz > 0 ? -fuzz : shine;
            v.metal = metal;
            v.glow = glow;
            v.sway = sway < 0 ? -sway * (1 - t) * (1 - t) : sway * t * t;
        }
        auto grow = shape == "ball" ? Point{1, 1, 1} : point(j["size"], {1, 1, 1});
        auto turned = point(j["turn"], {}, 360) * .017453293f, at = point(j["at"], {});
        auto spin = Turn::from({0, 0, turned.z}) * Turn::from({0, turned.y, 0}) * Turn::from({turned.x, 0, 0});
        auto &to = alpha < 1 ? look.clear : look.solid;
        for (int copy = 0; copy < int(around); ++copy)
            for (bool other : {false, true}) {
                if (other && !j["mirror"].num(0, 0, 1))
                    continue;
                Mesh one = m;
                auto about = Turn::from({0, 6.2831853f * float(copy) / around, 0});
                for (auto &v : one.vertices) {
                    auto p = v.at;
                    p.z += out;
                    p = about * p;
                    p = {p.x * grow.x, p.y * grow.y, p.z * grow.z};
                    if (bent)
                        p.z -= p.x * p.x / (2 * bent);
                    if (lift)
                        p.y += p.x * p.x / (2 * lift);
                    p = spin * p + at;
                    if (other)
                        p.x = -p.x;
                    v.at = p;
                }
                if (other)
                    for (size_t i = 0; i < one.indices.size(); i += 3)
                        std::swap(one.indices[i], one.indices[i + 1]);
                soften(one);
                if (to.vertices.size() + one.vertices.size() > 60000)
                    throw std::runtime_error("too many shapes");
                auto base = uint32_t(to.vertices.size());
                to.vertices.insert(to.vertices.end(), one.vertices.begin(), one.vertices.end());
                for (auto i : one.indices)
                    to.indices.push_back(base + i);
                for (auto &v : one.vertices)
                    look.reach = std::max(look.reach, (v.at - look.on.still()).length() + v.sway);
            }
    }

    static std::vector<Point> skin(std::initializer_list<unsigned> of)
    {
        std::vector<Point> out;
        for (auto i : of)
            out.push_back(flat(canonical(i)));
        return out;
    }
    void stroke(const Json &j)
    {
        std::vector<std::vector<Point>> lines;
        bool closed = j["closed"].num(1, 0, 1) > 0;
        float width = j["width"].num(0, 0, 10);
        auto on = j["on"].text;
        auto lash = [&](std::initializer_list<unsigned> of) {
            lines = {curve(skin(of), false, 4)};
            closed = false;
        };
        if (on == "lips")
            lines = {curve(skin({61, 146, 91, 181, 84, 17, 314, 405, 321, 375, 291, 409, 270, 269, 267, 0, 37, 39, 40, 185}), true, 3),
                     skin({78, 95, 88, 178, 87, 14, 317, 402, 318, 324, 308, 415, 310, 311, 312, 13, 82, 81, 80, 191})};
        else if (on == "brow")
            lines = {curve(skin({276, 283, 282, 295, 285, 336, 296, 334, 293, 300}), true, 3)};
        else if (on == "eye")
            lines = {curve(skin({362, 382, 381, 380, 374, 373, 390, 249, 263, 466, 388, 387, 386, 385, 384, 398}), true, 3)};
        else if (on == "lid")
            lines = {curve(skin({362, 398, 384, 385, 386, 387, 388, 466, 263, 467, 260, 259, 257, 258, 286, 414, 463}), true, 3)};
        else if (on == "upper lash")
            lash({398, 384, 385, 386, 387, 388, 466, 263});
        else if (on == "lower lash")
            lash({263, 249, 390, 373, 374, 380, 381, 382});
        else if (on == "face")
            lines = {curve({{0, 7.9f}, {6, 7}, {10.5f, 4}, {11.4f, 0}, {9.6f, -5}, {5, -8.6f}, {0, -9.2f}, {-5, -8.6f}, {-9.6f, -5}, {-11.4f, 0}, {-10.5f, 4}, {-6, 7}}, true, 5)};
        else if (on.empty())
            lines = {line(j["line"], closed, int(j["round"].num(6, 0, 16)))};
        else
            throw std::runtime_error("an unknown place to paint");
        if (!width && !closed)
            throw std::runtime_error("an open line needs a width");
        auto mode = j["mode"].text;
        size_t canvas = mode.empty() || mode == "tint" ? 0 : mode == "cover" ? 1 : mode == "soften" ? 2 : 3;
        if (canvas == 3)
            throw std::runtime_error("an unknown way to paint");
        auto c = color(j["color"], 0xffffff);
        c = dyed(j, c, c);
        for (bool other : {false, true}) {
            if (other && !j["mirror"].num(0, 0, 1))
                continue;
            if (other)
                for (auto &l : lines)
                    for (auto &p : l)
                        p.x = -p.x;
            look.paint[canvas].draw(lines, closed, width, j["taper"].num(0, 0, 1) > 0, j["soft"].num(.15f, 0, 8), c, j["strength"].num(1, 0, 1));
        }
        if (canvas == 2)
            // Soft skin never blurs what has to stay sharp.
            for (float s : {1.f, -1.f})
                for (auto of : {skin({362, 382, 381, 380, 374, 373, 390, 249, 263, 466, 388, 387, 386, 385, 384, 398}),
                                skin({276, 283, 282, 295, 285, 336, 296, 334, 293, 300}),
                                skin({61, 146, 91, 181, 84, 17, 314, 405, 321, 375, 291, 409, 270, 269, 267, 0, 37, 39, 40, 185}),
                                std::vector<Point>{{1.6f, -.6f, 0}, {1.6f, -2.4f, 0}, {-1.6f, -2.4f, 0}, {-1.6f, -.6f, 0}}}) {
                    for (auto &p : of)
                        p.x *= s;
                    keep.push_back(of);
                }
    }
    std::vector<std::vector<Point>> keep;

    void bend(const Json &j)
    {
        auto reach = point(j["reach"], {2, 2, 0}, 14);
        auto move = point(j["move"], {}, 5);
        Bend b{Anchor::read(j["at"], "nose"), reach.x, reach.y, j["size"].num(1, .45f, 3), move.x, move.y, when(j["when"])};
        if (reach.x < .3f || reach.y < .3f)
            throw std::runtime_error("a bend needs some reach");
        if (std::hypot(move.x / reach.x, move.y / reach.y) > .6f)
            throw std::runtime_error("a bend moves too far for its reach");
        look.bends.push_back(b);
        if (j["mirror"].num(0, 0, 1)) {
            b.at = b.at.mirrored();
            b.mx = -b.mx;
            look.bends.push_back(b);
        }
    }

    void effect(const Json &j)
    {
        Magic m{};
        int k = 0;
        while (k < Kinds && j["what"].text != kinds[k])
            ++k;
        if (k == Kinds)
            throw std::runtime_error("an unknown effect");
        m.what = Kind(k);
        m.from = Anchor::read(j["from"], "mouth");
        m.mirror = j["mirror"].num(0, 0, 1) > 0;
        m.when = when(j["when"]);
        m.rate = j["rate"].num(6, .2f, 40);
        m.size = j["size"].num(1.5f, .2f, 12);
        m.speed = j["speed"].num(8, 0, 60);
        m.life = j["life"].num(1.6f, .2f, 8);
        m.spread = j["spread"].num(40, 0, 180) * .017453293f;
        m.fall = j["fall"].num(0, -40, 60);
        m.angle = j["angle"].num(0, -180, 180) * .017453293f;
        m.area = j["area"].num(m.size, 0, 40);
        for (auto &c : j["colors"].list)
            m.colors.push_back(color(c, 0xffffff));
        if (m.colors.empty())
            m.colors.push_back(color(j["color"], 0xffffff));
        if (dye >= 0 && j["dye"].num(0, 0, 1))
            m.colors = {uint32_t(dye)};
        look.dyes |= j["dye"].num(0, 0, 1) > 0;
        look.magic.push_back(m);
    }

  public:
    Reader(const Json &json, int color, Look &out) : j(json), dye(color), look(out)
    {
        if (j.kind != Json::Map)
            throw std::runtime_error("a look is a map");
        look.id = j["id"].text;
        look.group = j["group"].text;
        look.when = when(j["when"]);
        look.on = Anchor::read(j["on"], "eyes");
        look.fit = j["fit"].num(0, 0, 1) > 0;
        size_t count = 0;
        for (auto key : {"parts", "paint", "bends", "magic"})
            count += j[key].list.size();
        if (count > 96)
            throw std::runtime_error("too many pieces");
        for (auto &p : j["parts"].list)
            p.checked([&] { part(p); });
        for (auto &p : j["paint"].list)
            p.checked([&] { stroke(p); });
        for (auto &p : j["bends"].list)
            p.checked([&] { bend(p); });
        for (auto &p : j["magic"].list)
            p.checked([&] { effect(p); });
        if (look.bends.size() > 16 || look.magic.size() > 8)
            throw std::runtime_error("too many pieces");
        auto &t = j["tone"];
        look.tone = {t["gray"].num(0, 0, 1), t["warm"].num(0, -1, 1), t["contrast"].num(0, -1, 1), t["bright"].num(0, -1, 1), t["edge"].num(0, 0, 1)};
        auto &b = j["behind"];
        look.behind = {b["clear"].num(0, 0, 1), b["blur"].num(0, 0, 1), b["dim"].num(0, 0, 1), b["gray"].num(0, 0, 1)};
        for (auto &c : look.paint)
            if (!c.rgba.empty())
                c.bleed();
        // Paint is for skin: never on the eyes themselves or inside the mouth.
        if (!look.paint[0].rgba.empty() || !look.paint[1].rgba.empty()) {
            auto right = skin({362, 382, 381, 380, 374, 373, 390, 249, 263, 466, 388, 387, 386, 385, 384, 398}), left = right;
            for (auto &p : left)
                p.x = -p.x;
            Canvas cut(4), lesser(2);
            for (auto &line : {right, left, skin({78, 95, 88, 178, 87, 14, 317, 402, 318, 324, 308, 415, 310, 311, 312, 13, 82, 81, 80, 191})})
                for (auto c : {&cut, &lesser})
                    c->draw({curve(line, true, 3)}, true, 0, false, .12f, 0xffffff, 1);
            look.paint[0].without(lesser);
            look.paint[1].without(cut);
        }
        if (!look.paint[2].rgba.empty()) {
            Canvas cut(2);
            cut.draw(keep, true, .5f, false, .4f, 0xffffff, 1);
            for (auto &line : keep)
                cut.draw({line}, true, 0, false, .2f, 0xffffff, 1);
            look.paint[2].without(cut);
        }
        if (!count && !look.tone && !look.behind && !j["model"] && !j["image"] && !j["shader"])
            throw std::runtime_error("an empty look");
    }
};

inline Look read_look(const Json &json, int dye = -1)
{
    Look look;
    Reader(json, dye, look);
    return look;
}
} // namespace face
