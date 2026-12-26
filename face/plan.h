// SPDX-License-Identifier: GPL-3.0-or-later
// A face model as a list of small jobs for the graphics card: read from the same graph and weights as the
// processor's version. Nothing here knows about OpenGL or Direct3D.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace face
{
enum Program : unsigned { FromImage, Points, Around, Each, Light, Programs };

struct Step {
    // Read as uvec4 p[6] by compute.glsl, which names each of them.
    uint32_t in, inW, inH, inS;
    uint32_t out, outW, outH, outS;
    uint32_t size, stride, pad, weights;
    uint32_t bias, act, slope, skip;
    uint32_t skipS, skipHalf, row, unused;
    float scale, shift, rest[2];
    // By `outS`.
    unsigned groups() const { return (outW * outH + 63) / 64; }
};
static_assert(sizeof(Step) == 96);

struct Job {
    Program program;
    Step step;
};

struct Plan {
    std::vector<Job> jobs;
    // Four 16 bit numbers for each place.
    std::vector<uint16_t> weights;
    // Places of four numbers that the jobs use for what is on its way.
    unsigned room = 0;
};

// Exact for what the models hold, which was 16 bits wide to begin with.
inline uint16_t half(float f)
{
    uint32_t u;
    std::memcpy(&u, &f, 4);
    uint32_t sign = u >> 16 & 0x8000, e = u >> 23 & 255, m = u & 0x7fffff;
    if (e >= 143)
        return uint16_t(sign | 0x7bff);
    if (e < 102)
        return uint16_t(sign);
    if (e < 113) {
        m |= 0x800000;
        unsigned by = 126 - e;
        return uint16_t(sign | ((m + (1u << (by - 1))) >> by));
    }
    return uint16_t(sign | (((e - 112) << 10 | m >> 13) + (m >> 12 & 1)));
}

struct Wanted {
    const char *name;
    unsigned at;
};

// `size` is the side of the picture it looks at, from `row` of the cut-outs on. What it finds goes to the places
// in `outputs`. The jobs keep their own things from `room` on.
inline void add(Plan &plan, const char *graph, const uint32_t *data, size_t bytes, unsigned size, unsigned row,
                float scale, float shift, std::initializer_list<Wanted> outputs, unsigned scratch, bool with_weights)
{
    struct Tensor {
        unsigned w, h, c, at = 0;
        size_t made = 0, used = 0;
        bool fixed = false;
        unsigned slices() const { return (c + 3) / 4; }
    };
    struct Made {
        Program program;
        int in, out, skip = -1;
        unsigned size = 0, stride = 0, pad = 0, weights = 0, bias = 0, slope = 0, act = 0;
        bool half = false;
    };
    // A value of the graph: a tensor, or one read at half its size by the job that adds it.
    struct Value {
        int tensor;
        bool half = false;
        int job = -1;
    };
    std::vector<Tensor> tensors;
    std::vector<Made> made;
    std::map<std::string, Value> values;
    auto bad = [](const char *why) { throw std::runtime_error(why); };
    const auto *cursor = reinterpret_cast<const uint8_t *>(data), *end = cursor + bytes;
    auto take = [&](size_t n) {
        if (size_t(end - cursor) < n)
            bad("short face model");
        auto p = cursor;
        cursor += n;
        return p;
    };
    // Weights are the same for every face, so only the first time they are kept. The places are counted each time.
    unsigned kept = with_weights ? unsigned(plan.weights.size() / 4) : 0;
    auto keep = [&](size_t fours) {
        unsigned at = kept;
        kept += unsigned(fours);
        if (with_weights)
            plan.weights.resize(size_t(kept) * 4);
        return at;
    };
    auto floats = [&](unsigned n) {
        auto from = take(n * 4);
        unsigned at = keep((n + 3) / 4);
        for (unsigned i = 0; with_weights && i < n; ++i) {
            float f;
            std::memcpy(&f, from + 4 * i, 4);
            plan.weights[size_t(at) * 4 + i] = half(f);
        }
        return at;
    };

    std::istringstream text(graph);
    std::string line;
    std::getline(text, line);
    std::getline(text, line);
    while (std::getline(text, line)) {
        std::istringstream words(line);
        std::string kind, name;
        unsigned ins = 0, outs = 0;
        words >> kind >> name >> ins >> outs;
        std::vector<std::string> in(ins), out(outs);
        for (auto &s : in)
            words >> s;
        for (auto &s : out)
            words >> s;
        std::map<int, int> with;
        for (std::string s; words >> s;)
            with[std::stoi(s)] = std::stoi(s.substr(s.find('=') + 1));
        if (kind == "Input") {
            tensors.push_back({size, size, 3});
            values[out[0]] = {0};
            continue;
        }
        auto first = values.at(in[0]);
        auto &t = tensors[size_t(first.tensor)];
        if (kind == "Split") {
            for (auto &o : out)
                values[o] = {first.tensor, first.half, -1};
        } else if (kind == "Convolution" || kind == "ConvolutionDepthWise") {
            const bool each = kind != "Convolution";
            const unsigned c = unsigned(with[0]), k = unsigned(with[1]), stride = unsigned(with[3]);
            const bool same = with[4] == -233;
            if (first.half || (each && (k != 3 || c != t.c)))
                bad("unexpected face model");
            const unsigned w = same ? (t.w + stride - 1) / stride : (t.w - k) / stride + 1;
            const unsigned over = same ? unsigned(std::max(0, int((w - 1) * stride + k) - int(t.w))) : 0;
            Made m{each ? Each : !first.tensor ? FromImage : k == 1 ? Points : Around, first.tensor, int(tensors.size())};
            m.size = k;
            m.stride = stride;
            m.pad = over / 2;
            const unsigned from = t.c, inS = t.slices(), outS = (c + 3) / 4, count = unsigned(with[6]);
            take(4); // the mark of 16 bit weights
            auto weights = take((size_t(count) * 2 + 3) / 4 * 4);
            if (count != (each ? c : c * from) * k * k)
                bad("unexpected face weights");
            auto at = [&](size_t i) {
                uint16_t v;
                std::memcpy(&v, weights + 2 * i, 2);
                return v;
            };
            if (each) {
                m.weights = keep(size_t(outS) * k * k);
                for (unsigned i = 0; with_weights && i < c; ++i)
                    for (unsigned j = 0; j < k * k; ++j)
                        plan.weights[(size_t(m.weights) + i / 4 * k * k + j) * 4 + i % 4] = at(size_t(i) * k * k + j);
            } else {
                // For each four that come out: each place around, each four that go in, a matrix.
                m.weights = keep(size_t(outS) * k * k * inS * 4);
                for (unsigned o = 0; with_weights && o < c; ++o)
                    for (unsigned i = 0; i < from; ++i)
                        for (unsigned j = 0; j < k * k; ++j)
                            plan.weights[(size_t(m.weights) + ((size_t(o / 4) * k * k + j) * inS + i / 4) * 4 + i % 4) * 4 +
                                         o % 4] = at((size_t(o) * from + i) * k * k + j);
            }
            m.bias = floats(c);
            tensors.push_back({w, w, c});
            values[out[0]] = {m.out, false, int(made.size())};
            made.push_back(m);
        } else if (kind == "ReLU" || kind == "PReLU") {
            if (first.job < 0 || made[size_t(first.job)].act)
                bad("unexpected face activation");
            auto &m = made[size_t(first.job)];
            m.act = kind == "ReLU" ? 1 : 2;
            if (m.act == 2)
                m.slope = floats(t.c);
            values[out[0]] = first;
        } else if (kind == "Pooling") {
            if (first.half)
                bad("unexpected face pooling");
            values[out[0]] = {first.tensor, true, -1};
        } else if (kind == "Padding") {
            // Channels that aren't there add nothing.
            values[out[0]] = first;
        } else if (kind == "BinaryOp") {
            auto main = values.at(in[1]);
            if (main.job < 0 || made[size_t(main.job)].skip >= 0 || made[size_t(main.job)].act)
                bad("unexpected face sum");
            made[size_t(main.job)].skip = first.tensor;
            made[size_t(main.job)].half = first.half;
            values[out[0]] = main;
        } else {
            bad("unknown face layer");
        }
    }
    if (cursor != end)
        bad("long face model");
    for (auto &o : outputs) {
        auto &t = tensors[size_t(values.at(o.name).tensor)];
        t.fixed = true;
        t.at = o.at;
    }
    for (size_t i = 0; i < made.size(); ++i) {
        tensors[size_t(made[i].out)].made = i;
        for (int t : {made[i].in, made[i].skip})
            if (t >= 0)
                tensors[size_t(t)].used = i;
    }
    // Each keeps its place only while something still reads it.
    struct Taken {
        unsigned from, to;
        size_t until;
    };
    std::vector<Taken> taken;
    for (size_t i = 0; i < made.size(); ++i) {
        auto &t = tensors[size_t(made[i].out)];
        if (t.fixed)
            continue;
        taken.erase(std::remove_if(taken.begin(), taken.end(), [&](auto &k) { return k.until < i; }), taken.end());
        std::sort(taken.begin(), taken.end(), [](auto &a, auto &b) { return a.from < b.from; });
        unsigned need = t.w * t.h * t.slices(), at = scratch;
        for (auto &k : taken) {
            if (k.from >= at + need)
                break;
            at = std::max(at, k.to);
        }
        t.at = at;
        taken.push_back({at, at + need, t.used});
        plan.room = std::max(plan.room, at + need);
    }
    for (auto &m : made) {
        auto &in = tensors[size_t(m.in)], &out = tensors[size_t(m.out)];
        Step s{};
        s.in = in.at, s.inW = in.w, s.inH = in.h, s.inS = in.slices();
        s.out = out.at, s.outW = out.w, s.outH = out.h, s.outS = out.slices();
        s.size = m.size, s.stride = m.stride, s.pad = m.pad, s.weights = m.weights;
        s.bias = m.bias, s.act = m.act, s.slope = m.slope;
        if (m.skip >= 0) {
            auto &skip = tensors[size_t(m.skip)];
            if (skip.w != out.w * (m.half ? 2 : 1))
                bad("unexpected face sum");
            s.skip = skip.at, s.skipS = skip.slices(), s.skipHalf = m.half;
        }
        s.row = row, s.scale = scale, s.shift = shift;
        plan.jobs.push_back({m.program, s});
    }
}
} // namespace face
