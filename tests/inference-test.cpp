// SPDX-License-Identifier: GPL-3.0-or-later
// The real models on a drawn head whose points are known: how far off, how steady, how late, and what a look costs.
#include "head.h"
#include "inference.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <cstring>
#include <string>
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#endif
using namespace face;
using fixture::Head;
using Clock = std::chrono::steady_clock;

static int failures;
static void expect(bool ok, const char *what)
{
    if (!ok) {
        printf("FAILED: %s\n", what);
        ++failures;
    }
}
static double cpu_ms()
{
#ifdef _WIN32
    FILETIME a, b, kernel, user;
    GetThreadTimes(GetCurrentThread(), &a, &b, &kernel, &user);
    auto ticks = [](FILETIME t) { return (uint64_t(t.dwHighDateTime) << 32) + t.dwLowDateTime; };
    return double(ticks(kernel) + ticks(user)) * .0001;
#else
    timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return double(t.tv_sec) * 1e3 + double(t.tv_nsec) * 1e-6;
#endif
}
static double peak_mib()
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS p{};
    GetProcessMemoryInfo(GetCurrentProcess(), &p, sizeof(p));
    return double(p.PeakWorkingSetSize) / 1048576;
#else
    rusage r{};
    getrusage(RUSAGE_SELF, &r);
    return double(r.ru_maxrss) / 1024;
#endif
}

// What the graphics card does: turned squares of the picture, each point an average of what it covers.
struct Camera {
    unsigned w, h;
    std::vector<uint32_t> picture;
    void cut(uint8_t *out, unsigned size, const Crop &crop, unsigned taps) const
    {
        for (unsigned y = 0; y < size; ++y)
            for (unsigned x = 0; x < size; ++x) {
                float sum[3]{};
                for (unsigned t = 0; t < taps * taps; ++t) {
                    auto p = crop.map((float(x) + (float(t % taps) + .5f) / float(taps)) / float(size) - .5f,
                                      (float(y) + (float(t / taps) + .5f) / float(taps)) / float(size) - .5f);
                    float fx = p.x - .5f, fy = p.y - .5f;
                    int ix = int(std::floor(fx)), iy = int(std::floor(fy));
                    fx -= float(ix);
                    fy -= float(iy);
                    for (int k = 0; k < 4; ++k) {
                        int sx = std::clamp(ix + (k & 1), 0, int(w) - 1), sy = std::clamp(iy + (k >> 1), 0, int(h) - 1);
                        float weight = (k & 1 ? fx : 1 - fx) * (k >> 1 ? fy : 1 - fy);
                        auto c = picture[size_t(sy) * w + size_t(sx)];
                        for (int j = 0; j < 3; ++j)
                            sum[j] += weight * float(c >> (8 * j) & 255);
                    }
                }
                auto q = out + (size_t(y) * crop_size + x) * 4;
                for (int j = 0; j < 3; ++j)
                    q[j] = uint8_t(sum[j] / float(taps * taps) + .5f);
                q[3] = 255;
            }
    }
    Frame frame(uint64_t time, const std::array<Crop, limit> &crops, unsigned faces, bool expressions,
                unsigned turn) const
    {
        Frame f;
        f.time = time;
        f.w = w;
        f.h = h;
        f.faces = faces;
        f.expressions = expressions;
        f.crops = crops;
        f.pixels.resize(size_t(Frame::rows(faces)) * crop_size * 4);
        bool missing = false;
        for (unsigned i = 0; i < faces; ++i) {
            missing |= !(crops[i].side > 0);
            if (crops[i].side > 0)
                cut(f.pixels.data() + size_t(wide_size + i * crop_size) * crop_size * 4, crop_size, crops[i], 2);
        }
        if (missing) {
            f.wide = search(w, h, turn);
            cut(f.pixels.data(), wide_size, f.wide, 8);
        }
        return f;
    }
};

// A tracker followed picture by picture, as the filter does.
struct Follow {
    Tracker &tracker;
    unsigned faces = 1;
    bool expressions = false;
    std::array<Crop, limit> next{};
    std::array<Motion, limit> motions{};
    Seen seen{};
    double spent = 0;
    unsigned looks = 0;
    uint64_t time = 1000000000;
    void look(const Camera &camera, uint64_t step = 33333333)
    {
        time += step;
        std::array<Crop, limit> crops{};
        for (unsigned i = 0; i < faces; ++i) {
            crops[i] = next[i];
            if (motions[i].serial) {
                std::array<Point, points> at;
                auto pose = motions[i].head(time);
                for (unsigned k = 0; k < points; ++k)
                    at[k] = pose.at(motions[i].on(k));
                crops[i] = region(at);
            }
        }
        auto f = camera.frame(time, crops, faces, expressions, looks);
        auto cpu = cpu_ms();
        seen = tracker.read(f);
        spent += cpu_ms() - cpu;
        ++looks;
        next = seen.next;
        for (unsigned i = 0; i < limit; ++i)
            motions[i].update(seen.faces[i], time);
    }
};
// The corners of the eyes, lids, nose, lips and chin: a drawn head has them where the model looks for them. Its
// hairline and cheeks are the model's guess, so the whole mesh is only told, not judged.
constexpr unsigned features[] = {1, 4, 33, 133, 159, 145, 362, 263, 386, 374, 61, 291, 0, 17, 13, 14, 48, 278, 152};
static double error(const Face &found, const Face &truth, bool all)
{
    double sum = 0;
    unsigned n = all ? mesh_points : unsigned(std::size(features));
    for (unsigned k = 0; k < n; ++k) {
        auto d = found.at[all ? k : features[k]] - truth.at[all ? k : features[k]];
        sum += std::hypot(d.x, d.y);
    }
    return sum / n;
}

static void still(Tracker &tracker)
{
    // Every kind of picture: how soon a face is found, and how far off its points are.
    struct Kind {
        const char *name;
        Head head;
        float most;
    };
    std::vector<Kind> kinds;
    auto kind = [&](const char *name, float most, auto &&change) {
        Head h;
        change(h);
        kinds.push_back({name, h, most});
    };
    kind("plain", 4, [](Head &) {});
    kind("dark skin", 4, [](Head &h) { h.skin = 0x6e4230; });
    kind("glasses", 4, [](Head &h) { h.glasses = true; });
    kind("beard", 4, [](Head &h) { h.beard = true; });
    kind("low light, grain", 5, [](Head &h) { h.light = .3f; h.noise = .06f; });
    kind("dark skin, low light", 6, [](Head &h) { h.light = .4f; h.noise = .05f; h.skin = 0x6e4230; });
    kind("blurred", 5, [](Head &h) { h.blur = 4; });
    kind("tilted 30", 5, [](Head &h) { h.roll = .52f; });
    kind("tilted -40", 5, [](Head &h) { h.roll = -.70f; });
    kind("turned 25", 5, [](Head &h) { h.yaw = .44f; });
    kind("turned -45", 9, [](Head &h) { h.yaw = -.79f; });
    kind("turned 60", 14, [](Head &h) { h.yaw = 1.05f; });
    kind("up 20", 7, [](Head &h) { h.pitch = .35f; });
    kind("down 20", 7, [](Head &h) { h.pitch = -.35f; });
    kind("far", 3, [](Head &h) { h.scale = 7; });
    kind("near", 9, [](Head &h) { h.scale = 28; });
    kind("at the edge", 6, [](Head &h) { h.cx = .1f; });
    kind("mouth open", 6, [](Head &h) { h.open = 1; });
    kind("hand on mouth", 16, [](Head &h) { h.hand = true; });
    printf("%-22s %7s %9s %9s %9s %9s\n", "1280x720", "looks", "features", "in cm", "whole", "scale");
    std::vector<Head> heads;
    for (auto &k : kinds)
        heads.push_back(k.head);
    fixture::Film film(heads, 1280, 720);
    for (auto &k : kinds) {
        Camera camera{1280, 720, film.at(unsigned(&k - kinds.data()))};
        Follow f{tracker};
        unsigned looks = 0;
        for (int i = 0; i < 12; ++i) {
            f.look(camera);
            if (!looks && f.seen.faces[0].serial)
                looks = unsigned(i) + 1;
        }
        if (!f.seen.faces[0].serial) {
            printf("%-22s missed\n", k.name);
            expect(false, k.name);
            continue;
        }
        auto truth = k.head.truth(1280, 720);
        auto e = error(f.seen.faces[0], truth, false);
        printf("%-22s %7u %9.2f %9.2f %9.2f %9.2f\n", k.name, looks, e, e / k.head.scale,
               error(f.seen.faces[0], truth, true), solve(f.seen.faces[0].at).scale / k.head.scale);
        expect(e < k.most && looks <= 8, k.name);
    }
    // The same head seen through the small picture an earlier version tracked in, for the difference a full cut makes.
    for (bool lesser : {true, false}) {
        double e = 0, tremble = 0;
        Point last;
        Follow f{tracker};
        std::vector<Head> grains(16);
        for (unsigned i = 0; i < 16; ++i) {
            grains[i].noise = .05f;
            grains[i].seed = i * 5 + 3;
        }
        fixture::Film noisy(grains, 1280, 720);
        for (unsigned i = 0; i < 16; ++i) {
            auto &h = grains[i];
            Camera camera{1280, 720, noisy.at(i)};
            if (lesser) {
                Camera thumb{320, 180, std::vector<uint32_t>(320 * 180)};
                for (unsigned y = 0; y < 180; ++y)
                    for (unsigned x = 0; x < 320; ++x) {
                        unsigned sum[3]{};
                        for (unsigned k = 0; k < 16; ++k)
                            for (int c = 0; c < 3; ++c)
                                sum[c] += camera.picture[(y * 4 + k / 4) * 1280 + x * 4 + k % 4] >> (8 * c) & 255;
                        thumb.picture[y * 320 + x] = 0xff000000u | sum[0] / 16 | sum[1] / 16 << 8 | sum[2] / 16 << 16;
                    }
                f.look(thumb);
                for (auto &p : f.seen.faces[0].at)
                    p = p * 4;
            } else {
                f.look(camera);
            }
            auto p = f.seen.faces[0].at[1];
            if (i > 5) {
                e += error(f.seen.faces[0], h.truth(1280, 720), false) / 10;
                tremble += std::hypot(p.x - last.x, p.y - last.y) / 10;
            }
            last = p;
        }
        printf("%s: features off %.2f px, trembling %.2f px before smoothing\n", lesser ? "from 320x180" : "cut in full", e, tremble);
    }

    // Pictures without a face.
    unsigned wrong = 0, blank = 0;
    for (int i = 0; i < 40; ++i) {
        Camera camera{640, 360, std::vector<uint32_t>(640 * 360)};
        for (unsigned y = 0; y < 360; ++y)
            for (unsigned x = 0; x < 640; ++x) {
                float v = i < 8 ? float(i) / 8 : i < 16 ? fixture::grain(x / (i - 7), y / (i - 7), i) :
                          i < 28 ? .5f + .5f * std::sin(float(x) * .01f * float(i - 14)) * std::cos(float(y) * .013f * float(i - 12)) :
                                   float((x / (8 * unsigned(i - 27)) + y / (8 * unsigned(i - 27))) & 1);
                camera.picture[y * 640 + x] = 0xff000000u | unsigned(v * 230) | unsigned(v * 180) << 8 | unsigned(v * 150) << 16;
            }
        Follow f{tracker};
        for (int k = 0; k < 4; ++k, ++blank) {
            f.look(camera);
            wrong += f.seen.faces[0].serial != 0;
        }
    }
    printf("without a face: %u wrong of %u\n", wrong, blank);
    expect(!wrong, "no face where there is none");

    // Expressions, each on its own.
    printf("expressions      %7s %7s %7s %7s %7s %7s %7s\n", "mouth", "brows", "smile", "blink", "winkL", "winkR", "kiss");
    for (int e = -1; e < Count; ++e) {
        Head h;
        if (e == Mouth) h.open = 1;
        if (e == Brows) h.brows = 1;
        if (e == Smile) h.smile = 1;
        if (e == Blink) h.left = h.right = 1;
        if (e == WinkLeft) h.left = 1;
        if (e == WinkRight) h.right = 1;
        if (e == Kiss) h.kiss = 1;
        Camera camera{1280, 720, h.pixels(1280, 720)};
        Follow f{tracker};
        f.expressions = true;
        for (int i = 0; i < 6; ++i)
            f.look(camera);
        printf("%-16s", e < 0 ? "none" : names[e]);
        for (float s : f.seen.faces[0].scores)
            printf(" %7.2f", s);
        printf("  (%u us)\n", f.seen.expressionUs);
        if (std::getenv("FACE_PICTURES")) {
            auto path = std::string(std::getenv("FACE_PICTURES")) + "/x" + std::to_string(e + 1) + ".rgba";
            if (auto file = fopen(path.c_str(), "wb")) {
                fwrite(camera.picture.data(), 4, camera.picture.size(), file);
                fclose(file);
            }
        }
    }
}

static void moving(Tracker &tracker)
{
    // A still head with camera grain, then one that moves and turns: at 30 looks a second and at 15.
    for (unsigned hz : {30u, 15u}) {
        Follow f{tracker};
        double tremble = 0, raw = 0, lag = 0, now = 0, worst = 0;
        Point last, lastRaw;
        unsigned n = 0;
        std::vector<Head> heads(40);
        for (unsigned i = 0; i < 40; ++i) {
            heads[i].noise = .05f;
            heads[i].seed = i * 7 + 1;
        }
        fixture::Film still(heads, 1280, 720);
        for (unsigned i = 0; i < 40; ++i) {
            Camera camera{1280, 720, still.at(i)};
            f.look(camera, 1000000000 / hz);
            auto p = f.motions[0].pose.at(f.motions[0].on(1));
            if (i > 12) {
                tremble += std::hypot(p.x - last.x, p.y - last.y);
                raw += std::hypot(f.seen.faces[0].at[1].x - lastRaw.x, f.seen.faces[0].at[1].y - lastRaw.y);
                ++n;
            }
            last = p;
            lastRaw = f.seen.faces[0].at[1];
        }
        printf("%u a second: still with grain, moves %.2f px a look (raw %.2f)", hz, tremble / n, raw / n);
        expect(tremble / n < .5, "steady");
        n = 0;
        auto at = [](double t) {
            Head h;
            h.noise = .02f;
            h.yaw = .55f * float(std::sin(t * 4.2));
            h.cx = .5f + .08f * float(std::sin(t * 3.1));
            h.roll = .2f * float(std::sin(t * 2.3));
            return h;
        };
        Follow m{tracker};
        unsigned lost = 0;
        heads.clear();
        for (unsigned i = 0; i < 3 * hz; ++i)
            heads.push_back(at(double(i) / hz));
        fixture::Film film(heads, 1280, 720);
        for (unsigned i = 0; i < 3 * hz; ++i) {
            double t = double(i) / hz;
            Camera camera{1280, 720, film.at(i)};
            m.look(camera, 1000000000 / hz);
            if (!m.motions[0].serial) {
                lost += i > 2;
                continue;
            }
            if (i < hz / 2)
                continue;
            // Drawn from two to two and a bit pictures later, on what the camera shows by then.
            for (double later : {0., .045, .070}) {
                auto truth = at(t + later).truth(1280, 720);
                auto pose = m.motions[0].head(m.time + uint64_t(later * 1e9));
                double e = 0;
                for (auto i : {1u, 33u, 133u, 263u, 362u, 61u, 291u}) {
                    auto d = pose.at(m.motions[0].on(i)) - truth.at[i];
                    e += std::hypot(d.x, d.y) / 7;
                }
                (later > 0 ? lag : now) += e / (later > 0 ? 2 : 1);
                worst = std::max(worst, e);
            }
            ++n;
        }
        printf(", moving off %.1f px at once, %.1f px when drawn later (worst %.1f), lost %u\n", now / n, lag / n, worst, lost);
        expect(!lost && lag / n < 14, "follows a moving head");
    }

    // Two faces, one leaves and comes back.
    {
        Head a, b;
        a.cx = .3f;
        b.cx = .72f;
        b.skin = 0x6e4230;
        auto left = a.pixels(1280, 720), both = b.pixels(1280, 720);
        for (unsigned y = 0; y < 720; ++y)
            std::copy_n(left.data() + y * 1280, 640, both.data() + y * 1280);
        Camera two{1280, 720, both}, one{1280, 720, left};
        Follow f{tracker, 2};
        for (int i = 0; i < 5; ++i)
            f.look(two);
        auto first = f.seen.faces[0].serial, second = f.seen.faces[1].serial;
        expect(first && second && first != second, "two faces");
        for (int i = 0; i < 4; ++i)
            f.look(one);
        expect((f.seen.faces[0].serial != 0) + (f.seen.faces[1].serial != 0) == 1, "one left");
        for (int i = 0; i < 4; ++i)
            f.look(two);
        expect(f.seen.faces[0].serial && f.seen.faces[1].serial && f.seen.faces[0].serial + f.seen.faces[1].serial > first + second, "and came back as a new one");
        printf("two faces: %u and %u, after leaving and coming back %u and %u\n", first, second, f.seen.faces[0].serial, f.seen.faces[1].serial);
    }
}

static void cost(Tracker &tracker)
{
    Camera camera{1280, 720, Head{}.pixels(1280, 720)};
    unsigned threads = std::max(1u, std::thread::hardware_concurrency());
    for (bool expressions : {false, true}) {
        Follow f{tracker, 1, expressions};
        f.look(camera);
        f.look(camera);
        f.spent = 0;
        f.looks = 0;
        for (int i = 0; i < 60; ++i)
            f.look(camera);
        double ms = f.spent / f.looks;
        printf("a look%s %.2f ms: %.2f%% of %u threads at 30 a second, %.2f%% at 15\n", expressions ? " with expressions" : "", ms, ms * 3 / threads, threads, ms * 1.5 / threads);
    }
    Follow empty{tracker};
    Camera nothing{640, 360, std::vector<uint32_t>(640 * 360, 0xff808080u)};
    for (int i = 0; i < 40; ++i)
        empty.look(nothing);
    printf("looking for a face %.2f ms, peak memory %.0f MiB\n", empty.spent / empty.looks, peak_mib());
}

int main(int argc, char **argv)
{
    // still, moving or cost: a part on its own, so that they can run side by side. All without a name.
    auto part = [&](const char *name) { return argc < 2 || !std::strcmp(argv[1], name); };
    auto start = Clock::now();
    auto tracker = cpu_tracker();
    printf("start %.1f ms\n", std::chrono::duration<double, std::milli>(Clock::now() - start).count());

    if (part("still"))
        still(*tracker);
    if (part("moving"))
        moving(*tracker);
    if (part("cost"))
        cost(*tracker);
    return failures ? 1 : 0;
}
