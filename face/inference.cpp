// SPDX-License-Identifier: GPL-3.0-or-later
// Google's face detector, landmarks and expressions. The first two run on the graphics card (compute.h) or, without
// one that can, by ncnn on one thread of the processor. The expressions are too small to be worth a trip there.
#include "inference.h"
#include "weights.h"
#include <chrono>
#include <net.h>
#include <stdexcept>

namespace face
{
namespace
{
ncnn::Mat input(const uint8_t *rgba, int size, float scale, float offset)
{
    ncnn::Mat out(size, size, 3);
    for (int k = 0; k < 3; ++k) {
        float *plane = out.channel(k);
        for (int y = 0; y < size; ++y) {
            auto row = rgba + size_t(y) * crop_size * 4 + k;
            for (int x = 0; x < size; ++x)
                *plane++ = row[x * 4] * scale + offset;
        }
    }
    return out;
}

struct Model {
    ncnn::Net net;
    Model(const char *param, const uint32_t *weights, size_t bytes)
    {
        net.opt.num_threads = 1;
        if (net.load_param_mem(param) || net.load_model(reinterpret_cast<const unsigned char *>(weights)) != bytes)
            throw std::runtime_error("invalid face model");
    }
    ncnn::Extractor start(const char *name, const ncnn::Mat &data)
    {
        auto run = net.create_extractor();
        if (run.input(name, data))
            throw std::runtime_error("invalid face input");
        return run;
    }
};

ncnn::Mat output(ncnn::Extractor &run, const char *name)
{
    ncnn::Mat out;
    if (run.extract(name, out) || out.empty())
        throw std::runtime_error("face model failed");
    return out;
}

// One result of a model, from the processor or from the card.
struct Numbers {
    ncnn::Mat mat;
    const float *found = nullptr;
    unsigned plane = 1;
    float operator()(unsigned c, unsigned i) const
    {
        return found ? found[(c / 4 * plane + i) * 4 + c % 4] : mat.channel(int(c))[i];
    }
};

// The points the expression model was trained on, in its order.
constexpr unsigned short told[] = {
    0,   1,   4,   5,   6,   7,   8,   10,  13,  14,  17,  21,  33,  37,  39,  40,  46,  52,  53,  54,  55,
    58,  61,  63,  65,  66,  67,  70,  78,  80,  81,  82,  84,  87,  88,  91,  93,  95,  103, 105, 107, 109,
    127, 132, 133, 136, 144, 145, 146, 148, 149, 150, 152, 153, 154, 155, 157, 158, 159, 160, 161, 162, 163,
    168, 172, 173, 176, 178, 181, 185, 191, 195, 197, 234, 246, 249, 251, 263, 267, 269, 270, 276, 282, 283,
    284, 285, 288, 291, 293, 295, 296, 297, 300, 308, 310, 311, 312, 314, 317, 318, 321, 323, 324, 332, 334,
    336, 338, 356, 361, 362, 365, 373, 374, 375, 377, 378, 379, 380, 381, 382, 384, 385, 386, 387, 388, 389,
    390, 397, 398, 400, 402, 405, 409, 415, 454, 466, 468, 469, 470, 471, 472, 473, 474, 475, 476, 477};
static_assert(sizeof(told) / sizeof(*told) == 146);

class Landmarker final : public Tracker
{
    std::unique_ptr<Model> detector, landmarks, blendshapes;
    std::array<unsigned, limit> serials{};
    std::array<Point, limit> centre{};
    std::array<float, limit> size{};
    unsigned serial = 0;

    // The best places that look like a face and aren't followed yet.
    void detect(const Frame &frame, Seen &seen)
    {
        struct Candidate {
            Crop crop;
            float score;
        };
        std::unique_ptr<ncnn::Extractor> run;
        if (frame.found.empty()) {
            if (!detector)
                detector = std::make_unique<Model>(face_detector_graph, face_detector_weights, sizeof(face_detector_weights));
            run = std::make_unique<ncnn::Extractor>(
                detector->start("v0", input(frame.pixels.data(), wide_size, 1 / 127.5f, -1)));
        }
        std::vector<Candidate> found;
        for (int grid : {16, 8}) {
            const int each = grid == 16 ? 2 : 6;
            Numbers scores, boxes;
            if (run) {
                scores.mat = output(*run, grid == 16 ? "score16" : "score8");
                boxes.mat = output(*run, grid == 16 ? "box16" : "box8");
                if (scores.mat.w != grid || scores.mat.h != grid || scores.mat.c != each || boxes.mat.c != 16 * each)
                    throw std::runtime_error("invalid detector output");
            } else {
                scores.found = frame.found.data() + 4 * (grid == 16 ? Found::score16 : Found::score8);
                boxes.found = frame.found.data() + 4 * (grid == 16 ? Found::box16 : Found::box8);
                scores.plane = boxes.plane = unsigned(grid * grid);
            }
            for (int a = 0; a < each; ++a) {
                for (int i = 0; i < grid * grid; ++i) {
                    // A logit: 0.4 is nearly 60 in 100.
                    const float score = scores(unsigned(a), unsigned(i));
                    if (!(score > .4f))
                        continue;
                    auto at = [&](int k) { return boxes(unsigned(16 * a + k), unsigned(i)) / wide_size; };
                    float x = (i % grid + .5f) / grid - .5f, y = (float(i / grid) + .5f) / grid - .5f;
                    auto p = frame.wide.map(x + at(0), y + at(1));
                    float side = 1.5f * frame.wide.side * std::max(at(2), at(3));
                    if (p.x < 0 || p.y < 0 || p.x >= frame.w || p.y >= frame.h || !(side >= 24 && side < 3 * frame.w))
                        continue;
                    found.push_back({{p.x, p.y, side, std::atan2(at(7) - at(5), at(6) - at(4))}, score});
                }
            }
        }
        std::sort(found.begin(), found.end(), [](auto &a, auto &b) { return a.score > b.score; });
        auto close = [](Point a, float s, const Crop &b) {
            return std::hypot(a.x - b.x, a.y - b.y) < .28f * (s + b.side);
        };
        for (auto &c : found) {
            unsigned free = limit;
            bool known = false;
            for (unsigned i = 0; i < frame.faces; ++i) {
                if (seen.faces[i].serial)
                    known |= close(centre[i], size[i], c.crop);
                else if (seen.next[i].side > 0)
                    known |= close({seen.next[i].x, seen.next[i].y, 0}, seen.next[i].side, c.crop);
                else
                    free = std::min(free, i);
            }
            if (free == limit)
                break;
            if (!known)
                seen.next[free] = c.crop;
        }
    }

    bool follow(const Frame &frame, unsigned slot, Face &f)
    {
        auto &crop = frame.crops[slot];
        Numbers at;
        if (frame.found.empty()) {
            if (!landmarks)
                landmarks = std::make_unique<Model>(face_landmarks_detector_graph, face_landmarks_detector_weights,
                                                    sizeof(face_landmarks_detector_weights));
            auto run = landmarks->start("v0", input(frame.crop(slot), crop_size, 1 / 255.f, 0));
            if (!(output(run, "presence")[0] > 0))
                return false;
            at.mat = output(run, "points");
            if (at.mat.c != points * 3)
                throw std::runtime_error("invalid landmark output");
        } else {
            at.found = frame.found.data() + size_t(slot) * Found::face * 4;
            if (!(at.found[Found::presence * 4] > 0))
                return false;
        }
        for (unsigned i = 0; i < points; ++i) {
            auto coord = [&](int k) { return at(3 * i + unsigned(k), 0) / crop_size; };
            auto p = crop.map(coord(0) - .5f, coord(1) - .5f);
            p.z = -coord(2) * crop.side;
            if (!std::isfinite(p.x + p.y + p.z))
                return false;
            f.at[i] = p;
        }
        auto next = region(f.at);
        if (!(next.side >= 24 && next.side < 4 * frame.w) || next.x < 0 || next.y < 0 || next.x >= frame.w ||
            next.y >= frame.h)
            return false;
        // Two places that grew into the same face: the older one stays.
        for (unsigned i = 0; i < slot; ++i)
            if (serials[i] && std::hypot(centre[i].x - next.x, centre[i].y - next.y) < .2f * (size[i] + next.side))
                return false;
        centre[slot] = {next.x, next.y, 0};
        size[slot] = next.side;
        return true;
    }

    void express(Face &f)
    {
        if (!blendshapes)
            blendshapes = std::make_unique<Model>(face_blendshapes_graph, face_blendshapes_weights,
                                                  sizeof(face_blendshapes_weights));
        constexpr int n = sizeof(told) / sizeof(*told);
        ncnn::Mat in(n, 2);
        Point middle;
        for (auto i : told)
            middle = middle + f.at[i] * (1.f / n);
        float reach = 0;
        for (auto i : told)
            reach += std::hypot(f.at[i].x - middle.x, f.at[i].y - middle.y) / n;
        float k = expression_scale / std::max(reach, 1e-3f);
        for (int i = 0; i < n; ++i) {
            in.row(0)[i] = (f.at[told[i]].x - middle.x) * k;
            in.row(1)[i] = (f.at[told[i]].y - middle.y) * k;
        }
        auto run = blendshapes->start("points", in);
        auto out = output(run, "scores");
        if (out.w != 52)
            throw std::runtime_error("invalid expression output");
        auto s = [&](int i) { return 1 / (1 + std::exp(-out.row(0)[i])); };
        float left = s(9), right = s(10);
        f.scores[Mouth] = s(25);
        f.scores[Brows] = std::max(s(3), (s(4) + s(5)) / 2);
        f.scores[Smile] = (s(44) + s(45)) / 2;
        f.scores[Blink] = std::min(left, right);
        f.scores[WinkLeft] = std::max(0.f, left - right);
        f.scores[WinkRight] = std::max(0.f, right - left);
        f.scores[Kiss] = s(38);
    }

  public:
    Seen read(const Frame &frame) override
    {
        Seen seen;
        float sum = 0;
        unsigned count = 0;
        for (unsigned i = 0; i < limit; ++i) {
            if (i >= frame.faces || !(frame.crops[i].side > 0) || !follow(frame, i, seen.faces[i])) {
                serials[i] = 0;
                continue;
            }
            // A cut-out follows the same face as the one before, or starts a new one.
            if (!serials[i])
                serials[i] = ++serial;
            seen.faces[i].serial = serials[i];
            if (!i && !frame.found.empty()) {
                sum = frame.found[Found::light * 4] * 255;
                count = 1;
            } else if (!i) {
                // How light the middle of the face is, so that what is drawn on it can match.
                auto p = frame.crop(i);
                for (unsigned y = 88; y < 176; y += 8)
                    for (unsigned x = 80; x < 176; x += 8, ++count) {
                        auto q = p + (y * crop_size + x) * 4;
                        sum += .3f * q[0] + .59f * q[1] + .11f * q[2];
                    }
            }
        }
        seen.light = count ? sum / float(count) / 255 : 0;
        if (frame.expressions) {
            auto start = std::chrono::steady_clock::now();
            for (auto &f : seen.faces)
                if (f.serial)
                    express(f);
            seen.expressionUs = unsigned(std::chrono::duration<float, std::micro>(std::chrono::steady_clock::now() - start).count());
        } else {
            blendshapes.reset();
        }
        if (frame.wide.side > 0)
            detect(frame, seen);
        return seen;
    }
};
} // namespace

std::unique_ptr<Tracker> cpu_tracker()
{
    return std::make_unique<Landmarker>();
}
} // namespace face
