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
enum Program : unsigned { FromImage, Points, Around, Each, Light, Told, Turn, Norm, Rich, Wide, Mean, Mask, Programs };

struct Step {
    // Read as uvec4 p[7] by compute.glsl, which names each of them.
    uint32_t in, inW, inH, inS;
    uint32_t out, outW, outH, outS;
    uint32_t size, stride, pad, weights;
    uint32_t bias, act, slope, skip;
    uint32_t skipS, skipHalf, row, skipPlane;
    float scale, shift, rest[2];
    // What is done to a value as it's read (`none`: nothing), and `skip` added after the curve.
    uint32_t gain, plus, twice, after;
    static constexpr uint32_t none = ~0u;
    // By `outS`.
    unsigned groups() const { return (outW * outH + 63) / 64; }
};
static_assert(sizeof(Step) == 112);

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
    bool uses(unsigned program) const
    {
        return std::any_of(jobs.begin(), jobs.end(), [&](auto &j) { return j.program == program; });
    }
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

// What both kinds of model are put together with.
struct Builder {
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
        int gain = -1, plus = -1;
        bool twice = false, after = false;
    };
    Plan &plan;
    const uint8_t *cursor, *end;
    // Weights are the same for every face: they are kept once, and the others get where that was.
    unsigned &kept;
    const bool with_weights;
    std::vector<Tensor> tensors;
    std::vector<Made> made;

    [[noreturn]] static void bad(const char *why) { throw std::runtime_error(why); }
    const uint8_t *take(size_t n)
    {
        if (size_t(end - cursor) < n)
            bad("short face model");
        auto p = cursor;
        cursor += n;
        return p;
    }
    unsigned keep(size_t fours)
    {
        unsigned at = kept;
        kept += unsigned(fours);
        if (with_weights)
            plan.weights.resize(size_t(kept) * 4);
        return at;
    }
    void put(unsigned at, unsigned i, float f)
    {
        if (with_weights)
            plan.weights[size_t(at) * 4 + i] = half(f);
    }
    std::vector<float> read(unsigned n)
    {
        std::vector<float> all(n);
        std::memcpy(all.data(), take(size_t(n) * 4), size_t(n) * 4);
        return all;
    }
    unsigned floats(unsigned n)
    {
        auto all = read(n);
        unsigned at = keep((n + 3) / 4);
        for (unsigned i = 0; i < n; ++i)
            put(at, i, all[i]);
        return at;
    }
    int tensor(unsigned w, unsigned h, unsigned c)
    {
        tensors.push_back({w, h, c});
        return int(tensors.size()) - 1;
    }
    void place(unsigned scratch, unsigned row, float scale, float shift);
};

// `size` is the side of the picture it looks at, from `row` of the cut-outs on. What it finds goes to the places
// in `outputs`. The jobs keep their own things from `scratch` on.
inline void add(Plan &plan, const char *graph, const uint32_t *data, size_t bytes, unsigned size, unsigned row,
                float scale, float shift, std::initializer_list<Wanted> outputs, unsigned scratch, unsigned &kept,
                bool with_weights)
{
    // A value of the graph: a tensor, or one read at half its size by the job that adds it.
    struct Value {
        int tensor;
        bool half = false;
        int job = -1;
    };
    auto start = reinterpret_cast<const uint8_t *>(data);
    Builder b{plan, start, start + bytes, kept, with_weights, {}, {}};
    auto &tensors = b.tensors;
    auto &made = b.made;
    std::map<std::string, Value> values;
    auto bad = Builder::bad;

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
            Builder::Made m{each ? Each : !first.tensor ? FromImage : k == 1 ? Points : Around, first.tensor, int(tensors.size())};
            m.size = k;
            m.stride = stride;
            m.pad = over / 2;
            const unsigned from = t.c, inS = t.slices(), outS = (c + 3) / 4, count = unsigned(with[6]);
            b.take(4); // the mark of 16 bit weights
            auto weights = b.take((size_t(count) * 2 + 3) / 4 * 4);
            if (count != (each ? c : c * from) * k * k)
                bad("unexpected face weights");
            auto at = [&](size_t i) {
                uint16_t v;
                std::memcpy(&v, weights + 2 * i, 2);
                return v;
            };
            if (each) {
                m.weights = b.keep(size_t(outS) * k * k);
                for (unsigned i = 0; with_weights && i < c; ++i)
                    for (unsigned j = 0; j < k * k; ++j)
                        plan.weights[(size_t(m.weights) + i / 4 * k * k + j) * 4 + i % 4] = at(size_t(i) * k * k + j);
            } else {
                // For each four that come out: each place around, each four that go in, a matrix.
                m.weights = b.keep(size_t(outS) * k * k * inS * 4);
                for (unsigned o = 0; with_weights && o < c; ++o)
                    for (unsigned i = 0; i < from; ++i)
                        for (unsigned j = 0; j < k * k; ++j)
                            plan.weights[(size_t(m.weights) + ((size_t(o / 4) * k * k + j) * inS + i / 4) * 4 + i % 4) * 4 +
                                         o % 4] = at((size_t(o) * from + i) * k * k + j);
            }
            m.bias = b.floats(c);
            tensors.push_back({w, w, c});
            values[out[0]] = {m.out, false, int(made.size())};
            made.push_back(m);
        } else if (kind == "ReLU" || kind == "PReLU") {
            if (first.job < 0 || made[size_t(first.job)].act)
                bad("unexpected face activation");
            auto &m = made[size_t(first.job)];
            m.act = kind == "ReLU" ? 1 : 2;
            if (m.act == 2)
                m.slope = b.floats(t.c);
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
    if (b.cursor != b.end)
        bad("long face model");
    for (auto &o : outputs) {
        auto &t = tensors[size_t(values.at(o.name).tensor)];
        t.fixed = true;
        t.at = o.at;
    }
    b.place(scratch, row, scale, shift);
}

// Finds each a place and makes the jobs.
inline void Builder::place(unsigned scratch, unsigned row, float scale, float shift)
{
    for (size_t i = 0; i < made.size(); ++i) {
        tensors[size_t(made[i].out)].made = i;
        for (int t : {made[i].in, made[i].skip, made[i].gain, made[i].plus})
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
            if (skip.w != out.w * (m.half ? 2 : 1) && (m.half || skip.w < out.w || out.h > 1))
                bad("unexpected face sum");
            s.skip = skip.at, s.skipS = skip.slices(), s.skipHalf = m.half, s.skipPlane = skip.w * skip.h;
        }
        s.gain = m.gain < 0 ? Step::none : tensors[size_t(m.gain)].at;
        s.plus = m.plus < 0 ? Step::none : tensors[size_t(m.plus)].at;
        s.twice = m.twice, s.after = m.after;
        s.row = row, s.scale = scale, s.shift = shift;
        plan.jobs.push_back({m.program, s});
    }
}

// The model of expressions: 146 points become 96 words of 64 numbers and one that gathers the answer, which four
// times are mixed with each other and then each by itself. `told` are the points it wants, found at `points`.
template <size_t n>
inline void add_expressions(Plan &plan, const uint32_t *data, size_t bytes, const unsigned short (&told)[n], float reach,
                            unsigned points, unsigned output, unsigned scratch, unsigned &kept, bool with_weights)
{
    constexpr unsigned words = 97, wide = 64, scores = 52;
    auto start = reinterpret_cast<const uint8_t *>(data);
    Builder b{plan, start, start + bytes, kept, with_weights, {}, {}};
    // One matrix, as a job of single points: of the `w` first of them, and only the first `some` of what comes out.
    auto dense = [&](int in, unsigned c, bool relu, unsigned w, int skip = -1, unsigned some = 0) {
        const auto from = b.tensors[size_t(in)];
        b.take(4); // the mark of 16 bit weights
        auto weights = b.take((size_t(c) * from.c * 2 + 3) / 4 * 4);
        const unsigned bias = b.floats(c);
        c = some ? some : c;
        Builder::Made m{Points, in, b.tensor(w, 1, c), skip};
        m.size = m.stride = 1;
        m.act = relu;
        m.weights = b.keep(size_t((c + 3) / 4) * from.slices() * 4);
        for (unsigned o = 0; with_weights && o < c; ++o)
            for (unsigned i = 0; i < from.c; ++i)
                std::memcpy(&plan.weights[(size_t(m.weights) + (size_t(o / 4) * from.slices() + i / 4) * 4 + i % 4) * 4 + o % 4],
                            weights + 2 * (size_t(o) * from.c + i), 2);
        m.bias = bias;
        b.made.push_back(m);
        return m.out;
    };
    const unsigned nothing = b.keep(wide / 4); // a bias of zero
    // Rows become columns. The first `pad` have only a one in their third number.
    auto turn = [&](int in, unsigned w, unsigned c, unsigned pad, int skip = -1) {
        Builder::Made m{Turn, in, b.tensor(w, 1, c), skip};
        m.pad = pad;
        m.bias = nothing;
        b.made.push_back(m);
        return m.out;
    };
    auto norm = [&](int in, bool turned, unsigned w) {
        const auto from = b.tensors[size_t(in)];
        Builder::Made m{Norm, in, turned ? b.tensor(w, 1, from.w) : b.tensor(w, 1, from.c)};
        m.size = turned;
        m.weights = b.floats(from.c);
        m.slope = b.floats(from.c);
        b.made.push_back(m);
        return m.out;
    };

    const unsigned list = b.keep((n + 3) / 4);
    for (unsigned i = 0; i < n; ++i)
        b.put(list, i, told[i]);
    const int all = b.tensor(1, 1, 1);
    b.tensors[0].fixed = true;
    b.tensors[0].at = points;
    Builder::Made first{Told, all, b.tensor(2, 1, unsigned(n))};
    first.weights = list;
    first.size = unsigned(n);
    b.made.push_back(first);
    int at = turn(dense(first.out, words - 1, false, 2), words, 3, 1);
    // The word that gathers comes from the weights, not from the points: a third number that only it has makes it.
    {
        b.take(4);
        std::vector<uint16_t> weights(wide * 2);
        std::memcpy(weights.data(), b.take(weights.size() * 2), weights.size() * 2);
        const auto bias = b.read(wide), token = b.read(wide);
        Builder::Made m{Points, at, b.tensor(words, 1, wide)};
        m.size = m.stride = 1;
        m.weights = b.keep(wide / 4 * 4);
        m.bias = b.keep(wide / 4);
        for (unsigned o = 0; o < wide; ++o) {
            b.put(m.bias, o, bias[o]);
            b.put(m.weights + o / 4 * 4 + 2, o % 4, token[o] - bias[o]);
            for (unsigned i = 0; with_weights && i < 2; ++i)
                plan.weights[(size_t(m.weights) + o / 4 * 4 + i) * 4 + o % 4] = weights[o * 2 + i];
        }
        b.made.push_back(m);
        at = m.out;
    }
    // The answer is read from the first word, so at the end nothing is made of the others.
    for (int i = 0; i < 4; ++i) {
        const unsigned left = i < 3 ? words : 1;
        at = turn(dense(dense(norm(at, true, wide), 384, true, wide), words, false, wide, -1, left), left, wide, 0, at);
        at = dense(dense(norm(at, false, left), 256, true, left), wide, false, left, at);
    }
    const int last = dense(at, scores, false, 1);
    b.tensors[size_t(last)].fixed = true;
    b.tensors[size_t(last)].at = output;
    if (b.cursor != b.end)
        b.bad("long face model");
    b.place(scratch, 0, reach, 1.01327896e-06f);
}

// The model that tells people from what is behind them: scripts/people_model.py already made its jobs. The answer
// leaves as a picture, so nothing of it is read back.
template <size_t T, size_t J, size_t W>
void add_people(Plan &plan, const int (&tensors)[T][3], const int (&jobs)[J][14], const uint32_t (&weights)[W])
{
    unsigned kept = 0;
    Builder b{plan, nullptr, nullptr, kept, true, {}, {}};
    for (auto &t : tensors)
        b.tensor(unsigned(t[0]), unsigned(t[1]), unsigned(t[2]));
    const auto fours = b.keep(sizeof(weights) / 8);
    std::memcpy(plan.weights.data() + size_t(fours) * 4, weights, sizeof(weights));
    for (auto &j : jobs) {
        Builder::Made m{Program(j[0]), j[1], j[2], j[6]};
        m.gain = j[3], m.plus = j[4], m.twice = j[5], m.after = j[7];
        m.act = unsigned(j[8]), m.size = unsigned(j[9]), m.stride = unsigned(j[10]), m.pad = unsigned(j[11]);
        m.weights = unsigned(j[12]), m.bias = unsigned(j[13]);
        b.made.push_back(m);
    }
    // The first is the camera's picture and the last the answer.
    b.tensors.front().fixed = b.tensors.back().fixed = true;
    b.place(0, 0, 1, 0);
}
} // namespace face
