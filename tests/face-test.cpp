// SPDX-License-Identifier: GPL-2.0-or-later
#include <QPainter>
// The face filter in an isolated libobs, on a drawn head. Parts, to run side by side:
//   looks [1/3]   each look against its saved picture, and what it may not touch; or a part of them
//   looks DIR     saves the pictures
//   life          off, hidden, bad requests, failures, events, closing in the middle
//   card          the models on the graphics card say what they say on the processor
//   people        the model that tells people from what is behind them
//   long [N]      N pictures, and the memory after them
//   bench ...     what it costs here (docs/FACE.md)
//   clip ...      the drawn head or a recorded clip as a webcam gives it, against every picture shown (tests/clip.h)
//   film OUT 1/3  raw 720p pictures of every look on a moving head
#include "stage.h"
#include "timing.h"
#include <cmath>
#include <set>
#include <sstream>
#ifndef _WIN32
#include <dirent.h>
#include <unistd.h>
#endif

using namespace stage;
constexpr float still_cx = .5f, still_cy = .56f;
static std::vector<std::string> events;
static std::mutex event_lock;

static void scripted()
{
    face::by_hand = true;
    face::clock_ns = [] { return now.load(); };
    face::factory = []() -> std::unique_ptr<face::Tracker> { return std::make_unique<Script>(); };
    face::emit = [](const char *source, const char *what) {
        std::lock_guard guard(event_lock);
        events.push_back(std::string(source) + ":" + what);
    };
}
static std::vector<uint32_t> pose(const fixture::Head &head)
{
    {
        std::lock_guard guard(lock);
        heads = {head};
    }
    auto pixels = head.pixels(w, h);
    show(pixels);
    return pixels;
}
static std::string put(const std::string &id, const char *more = "")
{
    return ask("{\"op\":\"set\",\"layers\":[{\"look\":\"" + id + "\"" + more + "}]}");
}
// The head doing what the look waits for.
static fixture::Head acting(const std::string &text, bool turned)
{
    fixture::Head head;
    head.cx = still_cx;
    head.cy = still_cy;
    if (turned) {
        head.yaw = .55f;
        head.pitch = .08f;
        head.roll = .12f;
    }
    active = 0;
    for (unsigned k = 0; k < face::Count; ++k)
        if (text.find(std::string("\"when\":\"") + face::names[k] + "\"") != std::string::npos)
            active = active | 1u << k;
    head.open = active & 1u << face::Mouth ? 1.f : 0.f;
    head.smile = active & 1u << face::Smile ? 1.f : 0.f;
    head.kiss = active & 1u << face::Kiss ? 1.f : 0.f;
    head.left = active & 1u << face::WinkLeft ? 1.f : 0.f;
    return head;
}

constexpr unsigned cell = 80, across = 12;
static std::vector<uint32_t> shrunk(const std::vector<uint32_t> &from)
{
    // The middle of the picture, 640 x 640 at 720p.
    std::vector<uint32_t> out(cell * cell);
    for (unsigned y = 0; y < cell; ++y)
        for (unsigned x = 0; x < cell; ++x) {
            unsigned sum[3]{};
            for (unsigned j = 0; j < 8; ++j)
                for (unsigned i = 0; i < 8; ++i)
                    for (unsigned k = 0; k < 3; ++k)
                        sum[k] += from[size_t(40 + y * 8 + j) * w + 320 + x * 8 + i] >> (8 * k) & 255;
            out[y * cell + x] = 0xff000000u | sum[0] / 64 | sum[1] / 64 << 8 | sum[2] / 64 << 16;
        }
    return out;
}

// The model of people, ready before a picture needs it: these tests move the time by hand, faster than it is made.
static std::shared_ptr<face::Card> people()
{
    face::allow_software_card();
    obs_enter_graphics();
    auto card = face::Card::shared(face::Card::People);
    obs_leave_graphics();
    card->make();
    return card;
}

// `share` as 1/3: the first of three parts.
static void test_looks(const char *share)
{
    unsigned part = 1, parts = 1;
    const char *folder = share && sscanf(share, "%u/%u", &part, &parts) != 2 ? share : nullptr;
    scripted();
    open();
    obs_source_inc_showing(camera);
    auto card = people();
    auto &all = face::gallery();
    const unsigned rows = (unsigned(all.size()) * 2 + across - 1) / across;
    std::vector<uint32_t> sheet(size_t(across) * cell * rows * cell, 0xff000000u);
    uint8_t *saved = nullptr;
    enum gs_color_format format = GS_UNKNOWN;
    uint32_t sw = 0, sh = 0;
    if (!folder) {
        saved = gs_create_texture_file_data("tests/looks.png", &format, &sw, &sh);
        check(saved && sw == across * cell && sh == rows * cell, "a saved picture of every look (tests/looks.png)");
    }
    bool good = true;
    unsigned at = 0;
    for (auto &[id, text] : all) {
        if (at / 2 % parts != part - 1) {
            at += 2;
            continue;
        }
        for (bool turned : {false, true}) {
            auto head = acting(text, turned);
            auto raw = pose(head);
            check(says(ask("{\"op\":\"off\"}"), "ready"), "take off");
            check(frame() == raw, "the camera as it is, without a filter");
            check(says(put(id), "\"ready\""), id.c_str());
            run(45);
            auto drawn = frame();
            size_t changed = 0, away = 0;
            auto json = face::Json::parse(text);
            const bool shape = json["group"].text == "shape";
            for (size_t i = 0; i < drawn.size(); ++i) {
                if (drawn[i] == raw[i])
                    continue;
                ++changed;
                float x = (float(i % w) - head.cx * float(w)) / head.scale, y = (float(i / w) - head.cy * float(h)) / head.scale;
                away += x * x + y * y > 20 * 20;
            }
            if (changed < 300 || (shape && away)) {
                printf("%s: %zu points changed, %zu of them far from the face\n", id.c_str(), changed, away);
                good = false;
            }
            auto lesser = shrunk(drawn);
            unsigned x0 = at % across * cell, y0 = at / across * cell;
            double off = 0;
            unsigned bad = 0;
            for (unsigned y = 0; y < cell; ++y)
                for (unsigned x = 0; x < cell; ++x) {
                    size_t to = size_t(y0 + y) * across * cell + x0 + x;
                    sheet[to] = lesser[y * cell + x];
                    if (!saved)
                        continue;
                    int most = 0;
                    for (unsigned k = 0; k < 3; ++k) {
                        int a = lesser[y * cell + x] >> (8 * k) & 255, b = saved[to * 4 + (format == GS_RGBA ? k : 2 - k)];
                        off += std::abs(a - b);
                        most = std::max(most, std::abs(a - b));
                    }
                    bad += most > 40;
                }
            off /= cell * cell * 3;
            if (saved && (off > 2 || bad > cell * cell / 100)) {
                printf("%s%s: %.2f off the saved picture, %u points far off\n", id.c_str(), turned ? ", turned" : "", off, bad);
                good = false;
            }
            if (folder) {
                std::vector<uint32_t> cut;
                for (unsigned y = 0; y < h; ++y)
                    cut.insert(cut.end(), drawn.begin() + size_t(y) * w + 280, drawn.begin() + size_t(y) * w + 1000);
                write(std::string(folder) + "/" + id + (turned ? "-turned.ppm" : ".ppm"), cut, 720, 720);
            }
            ++at;
        }
    }
    bfree(saved);
    if (folder)
        write(std::string(folder) + "/looks.ppm", sheet, across * cell, rows * cell);
    check(good, "every look as saved");
    printf("%zu looks, in front and turned, part %u of %u\n", all.size(), part, parts);
    obs_source_dec_showing(camera);
    ask("{\"op\":\"off\"}");
}

static unsigned threads()
{
    unsigned n = 0;
#ifndef _WIN32
    auto dir = opendir("/proc/self/task");
    while (readdir(dir))
        ++n;
    closedir(dir);
#endif
    return n;
}
static void settle()
{
    // OBS ticks without drawing, and ends what was taken off.
    for (unsigned i = 0; i < 200 && alive; ++i) {
        obs_enter_graphics();
        if (auto f = camera ? filter() : nullptr)
            f->tick();
        obs_leave_graphics();
        os_sleep_ms(10);
        obs_wait_for_destroy_queue();
    }
}

static void test_effects(const char *folder)
{
    scripted();
    open();
    obs_source_inc_showing(camera);
    fixture::Head head;
    head.cy = .61f;
    head.scale = 15;
    auto raw = pose(head);
    check(says(ask(R"({"op":"play","effect":"none"})"), "invalid") && !filter(), "unknown effect changes nothing");
    check(says(ask(R"({"op":"play","effect":"bonk","speed":0})"), "invalid") && !filter(), "bad speed");
    check(says(ask(R"({"op":"play","art":"{}"})"), "invalid") && !filter(), "invalid art");
    check(says(ask(R"({"op":"play","look":"cat"})"), "invalid") && !filter(), "no endless effect");
    check(says(ask(R"({"op":"check","requireEffect":true,"layers":[{"look":"cat"}]})"), "invalid"), "no endless draft");
    check(says(put("shades"), "ready"), "persistent look");
    check(says(ask(R"({"op":"play","effect":"bonk","speed":200})"), "ready"), "speed");
    now += 1300000000;
    auto status = ask(R"({"op":"status"})");
    check(!says(status, "bonk") && says(status, "shades"), "the timer belongs to OBS");
    check(says(ask(R"({"op":"play","effect":"pie"})"), "pie"), "play again");
    check(says(ask(R"({"op":"play","effect":"bonk","speed":401})"), "invalid"), "bad replacement");
    check(says(ask(R"({"op":"status"})"), "pie"), "failed play preserves the previous effect");
    status = ask(R"({"op":"stop"})");
    check(!says(status, "pie") && says(status, "shades"), "stop leaves looks alone");
    ask(R"({"op":"off"})");
    constexpr unsigned side = 240, frames = 6;
    std::vector<uint32_t> strip(side * frames * side * std::size(face::effects));
    unsigned row = 0;
    for (auto &entry : face::effects) {
        auto answer = ask(std::string(R"({"op":"play","effect":")") + entry.id + R"("})");
        if (!says(answer, "ready"))
            printf("%s: %s\n", entry.id, answer.c_str());
        check(says(answer, "ready"), entry.id);
        unsigned previous = 0, col = 0;
        for (unsigned frameNumber : {10, 16, 20, 25, 37, 53}) {
            run(frameNumber - previous);
            previous = frameNumber;
            auto pixels = frame();
            if (frameNumber == 25)
                check(pixels != raw, "visible on impact");
            for (unsigned y = 0; y < side; ++y)
                for (unsigned x = 0; x < side; ++x)
                    strip[(row * side + y) * frames * side + col * side + x] = pixels[(y * 3) * w + (w - side * 3) / 2 + x * 3];
            ++col;
        }
        ++row;
        now += 1000000000;
        frame();
        check(filter()->layers.empty() && !says(ask(R"({"op":"status"})"), entry.id), "effect leaves once");
    }
    if (folder)
        write(std::string(folder) + "/effects.ppm", strip, side * frames, side * row);
    obs_source_dec_showing(camera);
}


static void test_life()
{
    scripted();
    auto before = threads();
    open();
    check(threads() == before && !alive, "loading starts nothing");
    fixture::Head head;
    head.cy = still_cy;
    auto raw = pose(head);
    check(frame() == raw && !obs_source_filter_count(camera), "nothing on the camera");

    check(says(ask(R"({"op":"set","layers":[{"look":"cat"},{"look":"shades","seconds":9}],"faces":2})"), "ready"), "wear two looks");
    {
        auto props = obs_source_properties(filter()->self);
        check(obs_properties_get(props, "gallery") && obs_properties_get(props, "clear") && !obs_properties_get(props, "pick"), "controls in OBS");
        obs_properties_destroy(props);
        auto saved = obs_save_source(camera);
        obs_data_set_string(saved, "name", "Reloaded");
        obs_data_erase(saved, "uuid");
        auto loaded = obs_load_source(saved);
        obs_data_release(saved);
        check(loaded, "load the scene");
        obs_wait_for_destroy_queue();
        auto child = obs_source_get_filter_by_name(loaded, face::title);
        check(child, "filter kept in collection");
        auto &copy = *static_cast<face::Filter *>(obs_obj_get_data(child));
        for (unsigned i = 0; i < 500; ++i) {
            {
                std::lock_guard guard(copy.lock);
                if (!copy.pending)
                    break;
            }
            os_sleep_ms(2);
        }
        {
            std::lock_guard guard(copy.lock);
            auto &restored = copy.wanted;
            if (restored.layers.empty())
                printf("restore: pending %d restoring %d leaving %d error %s\n", copy.pending, copy.restoring, copy.leaving, copy.error.c_str());
            check(restored.faces == 2 && restored.layers.size() == 1 && restored.layers.front().key == "cat", "only lasting looks return");
        }
        obs_source_release(child);
        obs_source_release(loaded);
    }
    check(says(ask(R"({"op":"next","group":"animals"})"), "shades"), "stepping leaves timers alone");
    check(says(ask(R"({"op":"next","group":"missing"})"), "invalid"), "bad group refused");
    ask(R"({"op":"off"})");
    check(says(ask(R"({"op":"watch"})"), "\"ready\"") && obs_source_filter_count(camera) == 1, "a look at the camera itself");
    frame();
    now += 2000000000ull;
    frame();
    check(says(ask(R"({"op":"status"})"), "cameraFps") && !alive, "its numbers, and no thread");
    now += 2500000000ull;
    frame();
    check(!obs_source_filter_count(camera), "it goes by itself");
    check(says(ask(R"({"op":"add","micUuid":"none such","layers":[]})"), "missing"), "a microphone that is gone stops nothing");
    obs_source_info audio{};
    audio.id = "test_microphone";
    audio.type = OBS_SOURCE_TYPE_INPUT;
    audio.output_flags = OBS_SOURCE_AUDIO;
    audio.get_name = [](void *) { return "Synthetic sound"; };
    audio.create = [](obs_data_t *, obs_source_t *s) -> void * { return s; };
    audio.destroy = [](void *) {};
    obs_register_source(&audio);
    auto mic = obs_source_create(audio.id, "Mic", nullptr, nullptr);
    std::string uuid = obs_source_get_uuid(mic);
    auto pair = R"({"op":"add","layers":[],"micUuid":")" + uuid + R"("})";
    // Its own tick takes it off, a moment later.
    auto filters = [&](size_t want) {
        for (int i = 0; i < 100 && obs_source_filter_count(mic) != want; ++i)
            os_sleep_ms(10);
        obs_wait_for_destroy_queue();
        return obs_source_filter_count(mic) == want;
    };
    check(says(ask(pair), "\"on\"") && filters(1), "a filter on the microphone");
    obs_source_set_name(mic, "Renamed");
    check(says(ask(pair), "\"on\"") && filters(1), "a renamed microphone is the same one");
    {
        // OBS saves which filters a source has. What a crash leaves in a collection takes itself off.
        auto saved = obs_save_source(mic);
        check(!obs_data_get_int(saved, "sync"), "no offset is saved");
        obs_data_set_string(saved, "name", "From a crash");
        obs_data_erase(saved, "uuid");
        auto old = obs_load_source(saved);
        obs_data_release(saved);
        check(old, "loaded again");
        std::swap(mic, old);
        check(filters(0), "what a crash left behind goes by itself");
        std::swap(mic, old);
        obs_source_release(old);
    }
    // OBS ends what was taken off when it has time. The microphone doesn't wait for that.
    auto old = obs_source_get_filter_by_name(camera, face::title);
    ask(R"({"op":"off"})");
    check(says(ask(pair), "\"on\"") && filters(1), "off, and at once on again");
    obs_source_release(old);
    ask(R"({"op":"off"})");
    check(filters(0) && !obs_source_get_sync_offset(mic), "off leaves the microphone as it was");
    check(says(ask(pair), "\"on\"") && filters(1), "on again");
    obs_source_release(mic);
    obs_wait_for_destroy_queue();
    check(says(ask(R"({"op":"status"})"), "missing") && says(ask(pair), "missing"), "a removed microphone");
    ask(R"({"op":"off"})");
    obs_wait_for_destroy_queue();

    // What can't be done is refused whole, with a reason, and changes nothing.
    for (auto bad : {R"({"op":"set","maxDelayMs":201})", R"({"op":"set","smoothing":101})", R"({"op":"dance"})", R"({"op":"set","layers":[{"look":"no such"}]})", R"({"op":"set","layers":[{}]})",
                     R"({"op":"set","layers":[{"look":"cat","art":"{}"}]})", R"({"op":"set","layers":[{"look":"cat","size":9000}]})",
                     R"({"op":"set","layers":[{"look":"cat"},{"picture":"Camera"}]})", R"({"op":"set","faces":9,"layers":[]})",
                     R"({"op":"set","layers":[{"art":"{"}]})", R"({"op":"set","layers":[{"art":"{\"parts\":[]}"}]})",
                     R"({"op":"set","layers":[{"art":"{\"parts\":[{\"shape\":\"ball\",\"size\":[1e9,1,1]}]}"}]})",
                     R"({"op":"set","layers":[{"art":"{\"parts\":[{\"shape\":\"cube\"}]}"}]})",
                     R"({"op":"set","layers":[{"art":"{\"bends\":[{\"size\":0}]}"}]})",
                     R"({"op":"set","layers":[{"art":"{\"bends\":[{\"reach\":[2,2],\"move\":[2,0]}]}"}]})",
                     R"({"op":"set","layers":[{"art":"{\"paint\":[{\"line\":[[0,0]],\"color\":\"red\"}]}"}]})"}) {
        auto answer = ask(bad);
        if (!says(answer, "invalid") || !says(answer, "why") || obs_source_filter_count(camera)) {
            printf("%s\n%s\n", bad, answer.c_str());
            check(false, "a bad request is refused");
        }
    }
    auto listed = ask(R"({"op":"looks"})");
    check(says(listed, "shades") && !obs_source_filter_count(camera), "the list needs no filter");
    for (auto id : {"lynx", "brass"}) {
        auto art = ask(std::string(R"({"op":"looks","look":")") + id + "\"}");
        check(says(art, "art") && says(ask(std::string(R"({"op":"preview","layers":[{"look":")") + id + "\"}]}"), "\"ready\""),
              "a look with a file of its own");
    }

    // Looks on the mannequin: no filter, no thread, and the camera is never asked.
    {
        auto plain = ask(R"({"op":"preview"})"), cat = ask(R"({"op":"preview","layers":[{"look":"cat"}]})"),
             turned = ask(R"({"op":"preview","turn":30,"tilt":-10,"layers":[{"look":"cat"}]})"),
             kiss = ask(R"({"op":"preview","doing":"kiss","layers":[{"look":"kisses"}]})");
        check(says(plain, "\"ready\"") && plain.size() > 360 * 360 * 4 && plain.size() < 360 * 360 * 4 + 200, "a picture");
        check(plain != cat && cat != turned && kiss != ask(R"({"op":"preview","doing":"kiss"})"), "of the look, as asked");
        check(cat == ask(R"({"op":"preview","layers":[{"look":"cat"}]})"), "the same each time");
        for (auto bad : {R"({"op":"preview","doing":"sneeze"})", R"({"op":"preview","turn":90})", R"({"op":"preview","layers":[{"look":"nope"}]})"})
            check(says(ask(bad), "invalid") && says(ask(bad), "why"), "a wrong preview is refused");
        check(!alive && !obs_source_filter_count(camera), "a preview leaves nothing on");
    }

    {
        auto cat = ask(R"({"op":"looks","look":"cat"})");
        check(says(cat, "art") && says(cat, "\"cat\"") && !says(cat, "crown"), "one look, as it is written");
    }

    // Hidden, then shown.
    check(says(put("cat"), "\"ready\""), "put on");
    run(5, false);
    check(frame() == raw && !alive, "hidden: no thread, nothing drawn");
    obs_source_inc_showing(camera);
    run(30);
    check(alive == 1 && looks > 3 && frame() != raw, "shown: found and drawn");
    auto status = ask(R"({"op":"status"})");
    check(says(status, "\"faces\":1") && says(status, "\"key\":\"cat\""), "status");
    for (auto word : {"points", "scores", "pixels", "rgba", "yaw"})
        check(!says(status, word), "an answer says nothing of the face itself");
    {
        auto saved = obs_save_source(camera);
        std::string text = obs_data_get_json(saved);
        obs_data_release(saved);
        check(says(text, "cat") && says(text, "layers"), "OBS keeps the look");
        for (auto word : {"points", "scores", "pixels", "rgba", "yaw", "workerUs", "events"})
            check(!says(text, word), "no tracking data or subscriptions in the collection");
    }

    check(says(ask(R"({"op":"set","quality":"unknown","layers":[]})"), "invalid"), "refuse an unknown quality");
    check(says(ask(R"({"op":"status"})"), "cat"), "refused quality changes nothing");
    for (auto mode : {"fastest", "lightest", "glued", "automatic"}) {
        check(says(ask(std::string(R"({"op":"add","quality":")") + mode + R"(","layers":[]})"), mode), "choose quality");
        run(8);
        auto f = filter();
        bool glued = mode == std::string("glued");
        check(f->told.delayMs == (glued ? 67u : 0u), "only glued delays the picture");
        check(glued == bool(f->history[0]), "only glued keeps pictures");
        if (glued) {
            auto changed = raw;
            changed[0] ^= 0xffffff;
            show(changed);
            run(2);
            check(frame()[0] == raw[0], "show the previous picture twice");
            run(1);
            check(frame()[0] == changed[0], "then show the captured picture");
            show(raw);
        }
    }

    // Nobody there: the picture is the camera's again, to the last point, and slower looks.
    nobody = true;
    run(30);
    check(frame() == raw, "nobody there");
    auto from = looks.load();
    run(60);
    check(looks - from <= 24, "looks less often for nobody");
    nobody = false;
    run(30);
    check(frame() != raw, "back again");

    // Events: only those asked for, once each.
    check(events.empty(), "no events unasked");
    ask(R"({"op":"set","events":385,"layers":[]})"); // mouth, found, lost
    run(15);
    active = 1u << face::Mouth | 1u << face::Smile;
    run(15);
    active = 0;
    run(15);
    nobody = true;
    run(30);
    {
        std::lock_guard guard(event_lock);
        std::vector<std::string> want{"Camera:mouth", "Camera:lost"};
        for (auto &e : events)
            printf("  %s\n", e.c_str());
        check(events == want, "events as they happen, and only those");
    }
    nobody = false;
    ask(R"({"op":"set","events":0,"layers":[]})");
    run(12, false);
    settle();
    check(!alive && frame() == raw, "nothing asked for: no thread");

    // Layers: several, one off, one for a time.
    check(says(ask(R"({"op":"set","layers":[{"look":"crown"},{"look":"natural","opacity":60}]})"), "natural"), "two looks");
    check(says(ask(R"({"op":"add","layers":[{"look":"shades","seconds":2,"size":130,"color":16711680}]})"), "\"left\":2"), "one more, for a time");
    run(30);
    auto three = frame();
    run(45);
    status = ask(R"({"op":"status"})");
    check(!says(status, "shades") && says(status, "crown") && frame() != three, "gone by itself");
    check(!says(ask(R"({"op":"remove","key":"crown"})"), "crown"), "one off");
    run(20);

    // The camera changes size, and is shown twice in a picture.
    w = 640;
    h = 480;
    pose(head);
    run(20);
    frame(false);
    frame(false);
    w = 1280;
    h = 720;
    pose(head);
    run(30);
    check(frame() != raw, "after another size");

    // The graphics device goes away: what was asked of it is dropped, and the next look is asked anew.
    obs_enter_graphics();
    filter()->capture.lost();
    obs_leave_graphics();
    from = looks;
    run(15);
    check(looks > from, "after a lost device");

    // A tracker that fails is tried again, with growing waits, and the camera stays on.
    static std::atomic<unsigned> tries;
    static std::atomic<bool> broken;
    broken = true;
    face::factory = []() -> std::unique_ptr<face::Tracker> {
        ++tries;
        if (broken)
            throw std::runtime_error("no");
        return std::make_unique<Script>();
    };
    ask(R"({"op":"off"})");
    settle();
    put("crown");
    for (int i = 0; i < 30 * 15; ++i) {
        now += 33333333;
        frame(false);
        os_sleep_ms(1);
    }
    printf("  %u tries in 15 seconds\n", tries.load());
    check(tries >= 3 && tries <= 5 && frame() == raw, "waits grow");
    check(says(ask(R"({"op":"status"})"), "retrying"), "says so");
    broken = false;
    // Past the longest wait. Then each picture waits for the card, as this made-up time goes much faster than it.
    now += 20000000000;
    run(30);
    auto back = ask(R"({"op":"status"})");
    printf("  %u tries, then %s\n", tries.load(), back.c_str());
    check(says(back, "\"ready\"") && frame() != raw, "and comes back by itself");

    // An own picture. One that goes away leaves the rest alone.
    obs_source_info image{};
    image.id = "image_source";
    image.type = OBS_SOURCE_TYPE_INPUT;
    image.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
    image.get_name = [](void *) { return "Image"; };
    static std::atomic<int> opened{0};
    image.create = [](obs_data_t *, obs_source_t *s) -> void * { return ++opened, s; };
    image.destroy = [](void *) { --opened; };
    image.get_width = image.get_height = [](void *) { return 64u; };
    image.video_render = [](void *, gs_effect_t *) { face::sprite(picture, 64, 64); };
    check(says(ask(R"({"op":"set","layers":[{"file":"/dev/null"}]})"), "can't be opened"), "a file that is no picture");
    obs_register_source(&image);
    auto own = obs_source_create(image.id, "Mine", nullptr, nullptr);
    check(says(ask(R"({"op":"set","layers":[{"picture":"Mine","on":"forehead","size":80}]})"), "\"ready\""), "an own picture");
    run(30);
    check(frame() != raw, "is drawn");
    obs_source_release(own);
    obs_wait_for_destroy_queue();
    run(10);
    check(frame() == raw, "and goes with its source");

    // And a file: OBS opens it, and closes it once it is off.
    {
        std::ofstream("face-own.png") << "x";
        check(says(ask(R"({"op":"set","layers":[{"file":"face-own.png","on":"forehead"}]})"), "\"ready\""), "a picture file");
        run(30);
        check(frame() != raw, "is drawn too");
        status = ask(R"({"op":"status"})");
        check(says(status, "face-own.png") && says(status, "forehead"), "and told back as asked");
        ask(R"({"op":"set","layers":[]})");
        run(15);
        settle();
        check(!opened, "and closed");
        remove("face-own.png");
    }

    // Two faces only when asked.
    fixture::Head left = head, right = head;
    left.cx = .27f;
    right.cx = .73f;
    left.scale = right.scale = 13;
    auto two = left.pixels(w, h), other = right.pixels(w, h);
    for (unsigned y = 0; y < h; ++y)
        std::copy_n(other.begin() + size_t(y) * w + w / 2, w / 2, two.begin() + size_t(y) * w + w / 2);
    show(two);
    {
        std::lock_guard guard(lock);
        heads = {left, right};
    }
    auto half = [&](const std::vector<uint32_t> &p, unsigned x0) {
        size_t n = 0;
        for (size_t i = 0; i < p.size(); ++i)
            n += (i % w >= w / 2) == (x0 > 0) && p[i] != two[i];
        return n;
    };
    put("crown");
    run(30);
    auto one = frame();
    check(half(one, 0) > 300 && !half(one, 1), "one face");
    ask(R"({"op":"set","faces":2,"layers":[{"look":"crown"}]})");
    run(30);
    one = frame();
    check(half(one, 0) > 300 && half(one, 1) > 300, "two faces");
    pose(head);

    // Its time ends while nobody draws it, the source is hidden, and OBS closes in the middle of a look.
    ask(R"({"op":"set","faces":1,"layers":[{"look":"crown","seconds":1}]})");
    run(5);
    now += 2000000000;
    settle();
    check(!alive, "ends without being drawn");
    put("crown");
    run(10);
    check(alive, "on again");
    obs_source_dec_showing(camera);
    settle();
    check(!alive, "hidden: no thread left");
    obs_source_inc_showing(camera);
    run(5);
    slow = 300;
    run(6, false);
    check(alive, "in the middle of a look");
    auto start = os_gettime_ns();
    obs_enter_graphics();
    filter()->stop();
    obs_leave_graphics();
    double ms = double(os_gettime_ns() - start) * 1e-6;
    printf("  stopped in %.2f ms with a look of 300 ms under way\n", ms);
    check(ms < 60, "the graphics thread never waits for a look");
    run(6, false);
    obs_source_dec_showing(camera);
}

static double resident()
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS p{};
    GetProcessMemoryInfo(GetCurrentProcess(), &p, sizeof(p));
    return double(p.WorkingSetSize) / 1048576;
#else
    long pages = 0, resident = 0;
    std::ifstream("/proc/self/statm") >> pages >> resident;
    return double(resident) * double(sysconf(_SC_PAGESIZE)) / 1048576;
#endif
}

static void test_long(unsigned pictures)
{
    scripted();
    open();
    obs_source_inc_showing(camera);
    fixture::Head head;
    head.open = 1;
    pose(head);
    active = 1;
    const char *sets[] = {R"({"op":"set","layers":[{"look":"brass"},{"look":"lynx"},{"look":"noir"}]})",
                          R"({"op":"set","layers":[{"look":"rainbow"},{"look":"crown"},{"look":"tiger"}]})",
                          R"({"op":"set","layers":[{"look":"party"},{"look":"big_mouth"}]})"};
    double after = 0;
    for (unsigned i = 0; i < pictures; ++i) {
        if (i % 150 == 0)
            ask(sets[i / 150 % 3]);
        if (i % 1000 == 700)
            obs_source_dec_showing(camera);
        if (i % 1000 == 720)
            obs_source_inc_showing(camera);
        now += 33333333;
        // Reading waits for the card, as OBS's own rhythm does: else what is not drawn yet piles up in the driver.
        frame(i % 8 == 0);
        if (i == pictures / 4)
            after = resident();
    }
    double end = resident();
    printf("%u pictures, %.1f MiB after a quarter, %.1f MiB at the end\n", pictures, after, end);
    check(end - after < 6, "memory doesn't grow");
    obs_source_dec_showing(camera);
}

#include "bench.h"
#include "author.h"
#include "library-test.h"
#include "latency.h"
#include "camera.h"
#include "clip.h"
#include "sync.h"

// One small picture of each look, for a gallery.
static void draw_previews(const std::string &folder)
{
    open();
    for (auto &[name, text] : face::gallery()) {
        std::string doing;
        for (auto word : face::names)
            if (text.find("\"when\":\"" + std::string(word) + "\"") != std::string::npos)
                doing = word;
        // What a shape does to a face is clearest from the front.
        const char *turn = text.find("\"group\":\"shape\"") != std::string::npos ? "0" : "-12";
        auto in = obs_data_create_from_json(("{\"op\":\"preview\",\"doing\":\"" + doing + "\",\"turn\":" + turn + ",\"layers\":[{\"look\":\"" + name + "\"}]}").c_str()),
             out = obs_data_create();
        face::request(in, out, nullptr);
        std::string rgb = obs_data_get_string(out, "rgb");
        check(!rgb.empty(), (name + ": " + obs_data_get_json(out)).c_str());
        std::ofstream(folder + "/" + name + ".rgb.b64") << rgb;
        obs_data_release(in);
        obs_data_release(out);
    }
    close();
}

// The same cut-outs for both. Also on a renderer without a card, where the filter itself uses the processor.
static void test_card()
{
    face::allow_software_card();
    std::shared_ptr<face::Card> card;
    obs_enter_graphics();
    card = face::Card::shared();
    obs_leave_graphics();
    if (card->failed()) {
        printf("  this card can't\n");
        check(getenv("STREAMERZ_FACE_NO_CARD"), "a card that runs the models");
        return;
    }
    // As the filter does: made aside, while the graphics thread goes on.
    std::thread([&] { card->make(); }).join();
    check(card->ready(), "the models are on the card");
    constexpr unsigned side = face::crop_size, wide = face::wide_size;
    face::Card::Answer answer;
    float worst = 0, light = 0, words = 0, most = 0;
    unsigned faces = 0, found = 0;
    for (int n = 0; n < 4; ++n) {
        face::Frame f;
        f.time = 1;
        f.w = f.h = 4 * side;
        f.faces = 3;
        f.expressions = true;
        f.crops[0].angle = .2f * float(n); // read upright by both
        f.pixels.assign(size_t(face::Frame::rows(3)) * side * 4, 40);
        // The third place has no face in it, so that one is looked for as well.
        for (unsigned i = 0; i < 3; ++i) {
            fixture::Head head;
            head.scale = 27;
            head.cy = .52f;
            head.yaw = float(n) * .22f - .3f;
            head.roll = float(i) * .1f;
            head.open = float(n) * .3f;
            head.smile = i ? .8f : 0;
            head.noise = .02f;
            head.light = 1 - .15f * float(n);
            const unsigned size = i < 2 ? side : wide;
            auto pixels = head.pixels(size, size);
            for (unsigned y = 0; y < size; ++y)
                memcpy(f.pixels.data() + ((i < 2 ? wide + i * side : 0) + y) * side * 4, pixels.data() + y * size, size * 4);
            if (i < 2)
                f.crops[i] = {side / 2.f, side / 2.f, float(side), f.crops[i].angle};
        }
        f.crops[1].x = 90; // or both are the same face
        f.crops[1].side = 128;
        f.wide = {side * 2.5f, side * 2.5f, float(side) * 2, 0}; // away from the other two
        auto by_processor = face::cpu_tracker()->read(f);
        const uint8_t *data = f.pixels.data();
        obs_enter_graphics();
        auto cuts = gs_texture_create(side, face::Frame::rows(3), GS_RGBA_UNORM, 1, &data, 0);
        check(card->run(cuts, f, answer), "it runs");
        gs_flush();
        const float *at = nullptr;
        for (int i = 0; i < 400 && !(at = card->map(answer)); ++i)
            os_sleep_ms(5);
        check(at != nullptr, "and answers");
        if (at) {
            f.found.assign(at, at + face::Found::all * 4);
            card->unmap(answer);
        }
        gs_texture_destroy(cuts);
        obs_leave_graphics();
        f.pixels.clear();
        auto by_card = face::cpu_tracker()->read(f);
        light = std::max(light, std::abs(by_card.light - by_processor.light));
        for (unsigned i = 0; i < 3; ++i) {
            auto &a = by_processor.faces[i], &b = by_card.faces[i];
            check(a.serial == b.serial, "the same faces");
            faces += a.serial > 0;
            for (unsigned k = 0; a.serial && k < face::points; ++k)
                worst = std::max(worst, (a.at[k] - b.at[k]).length());
            for (unsigned k = 0; k < face::Count; ++k)
                words = std::max(words, std::abs(a.scores[k] - b.scores[k])), most = std::max(most, b.scores[k]);
            auto &c = by_processor.next[i], &d = by_card.next[i];
            check((c.side > 0) == (d.side > 0), "the same places to look at next");
            found += c.side > 0;
            worst = std::max(worst, std::hypot(c.x - d.x, c.y - d.y) + std::abs(c.side - d.side));
        }
    }
    printf("  %u faces and %u places, at most %.4f px, %.4f of light and %.4f of an expression (up to %.2f) apart\n", faces, found, worst, light,
           words, most);
    check(faces >= 4 && found >= 1 && most > .3f, "there were faces to compare");
    check(worst < .02f && light < .01f && words < .01f, "the card says what the processor says");
    obs_enter_graphics();
    answer.clear();
    card = nullptr;
    obs_leave_graphics();
}

// A whole filter that hides the room. Whatever goes wrong, the room never shows.
static void test_room(std::shared_ptr<face::Card> &card)
{
    using stage::w, stage::h;
    scripted();
    open();
    obs_source_inc_showing(camera);
    fixture::Head head;
    head.cy = still_cy;
    auto raw = pose(head);
    const size_t nose = size_t(head.cy * float(h)) * w + w / 2, corner = size_t(60) * w + 60;
    check(says(put("no_room"), "\"ready\"") && !alive, "it needs no face");
    run(20);
    auto drawn = frame();
    check(drawn[nose] == raw[nose] && drawn[corner] == 0 && !alive, "the person as they are, and no room");
    put("soft_room");
    run(20);
    drawn = frame();
    size_t off = 0;
    for (size_t i = 0; i < drawn.size(); ++i)
        off += drawn[i] != raw[i];
    check(drawn[nose] == raw[nose] && drawn[corner] >> 24 == 255 && off > drawn.size() / 4, "the room out of focus");
    check(says(ask(R"({"op":"set","layers":[{"look":"no_room"},{"look":"crown"}]})"), "\"ready\""), "with a crown");
    run(45);
    drawn = frame();
    const size_t above = size_t((head.cy * float(h)) - head.scale * 12) * w + w / 2;
    check(drawn[above] >> 24 == 255 && drawn[corner] == 0 && alive == 1, "the crown isn't part of the room");

    // The card is gone: nobody and nothing, until there is a model again.
    put("no_room");
    run(20);
    auto old = card;
    card->lost();
    card = nullptr;
    auto shows = [&](const std::vector<uint32_t> &p) { return std::count_if(p.begin(), p.end(), [](auto c) { return c != 0; }); };
    now += 33333333;
    check(!shows(frame()), "without the model nothing shows");
    old = nullptr;
    bool back = false;
    for (int i = 0; i < 200 && !back; ++i) {
        now += 33333333;
        drawn = frame();
        check(drawn[corner] == 0, "the room stays hidden");
        back = drawn[nose] == raw[nose];
        os_sleep_ms(10);
    }
    check(back, "and the person is back by themselves");
    // Off screen and on again.
    obs_source_dec_showing(camera);
    now += 1000000000;
    frame();
    check(!filter()->full, "hidden, it holds nothing");
    obs_source_inc_showing(camera);
    for (int i = 0; i < 20; ++i) {
        now += 33333333;
        check(frame()[corner] == 0, "shown again, the room isn't");
        os_sleep_ms(10);
    }
    ask("{\"op\":\"off\"}");
    check(frame() == raw, "and off, all is as it was");
    obs_source_dec_showing(camera);
    // A card that can't refuses, with the reason.
    face::on_card = false;
    auto no = put("no_room");
    check(says(no, "invalid") && says(no, "graphics card"), "refused with the reason");
    face::on_card = true;
}

// Who is in the picture, and where: the drawn head, moved about. With a folder, writes what it saw and what it said.
static void test_people(const char *folder)
{
    face::allow_software_card();
    constexpr unsigned w = face::Card::Cutout::w, h = face::Card::Cutout::h;
    auto from = os_gettime_ns();
    auto card = people();
    if (card->failed()) {
        printf("  this card can't\n");
        check(getenv("STREAMERZ_FACE_NO_CARD"), "a card that runs the models");
        return;
    }
    printf("  made in %.0f ms\n", double(os_gettime_ns() - from) / 1e6);
    check(card->ready(), "the model is on the card");
    face::Card::Cutout out;
    for (int n = 0; card->ready() && n < 3; ++n) {
        fixture::Head head;
        head.scale = 5.5f;
        head.cx = .35f + .15f * float(n);
        head.cy = .5f;
        head.noise = .02f;
        auto pixels = head.pixels(w, h);
        auto data = reinterpret_cast<const uint8_t *>(pixels.data());
        obs_enter_graphics();
        auto picture = gs_texture_create(w, h, GS_RGBA_UNORM, 1, &data, 0);
        from = os_gettime_ns();
        for (int k = 0; k < 8; ++k)
            check(card->find(picture, out), "it runs");
        auto stage = gs_stagesurface_create(w, h, GS_R32F);
        gs_stage_texture(stage, out.mask);
        uint8_t *at = nullptr;
        uint32_t line = 0;
        std::vector<float> mask(size_t(w) * h);
        check(gs_stagesurface_map(stage, &at, &line), "and answers");
        for (unsigned y = 0; at && y < h; ++y)
            memcpy(mask.data() + size_t(y) * w, at + y * line, w * 4);
        auto took = double(os_gettime_ns() - from) / 8e6;
        gs_stagesurface_unmap(stage);
        gs_stagesurface_destroy(stage);
        gs_texture_destroy(picture);
        obs_leave_graphics();
        auto spot = [&](float x, float y) { return mask[size_t(y * h) * w + size_t(x * w)]; };
        double sum = 0;
        for (auto v : mask)
            sum += v / double(mask.size());
        printf("  %.1f ms, %.1f%% of the picture is a person: %.3f on the nose, %.3f and %.3f beside\n", took, sum * 100,
               spot(head.cx, head.cy), spot(.03f, .1f), spot(.97f, .1f));
        check(spot(head.cx, head.cy) > .95f && spot(.03f, .1f) < .05f && spot(.97f, .1f) < .05f, "the person and nothing else");
        if (folder) {
            auto name = std::string(folder) + "/" + std::to_string(n);
            if (auto f = fopen((name + ".rgba").c_str(), "wb"))
                fwrite(pixels.data(), 4, pixels.size(), f), fclose(f);
            if (auto f = fopen((name + ".mask").c_str(), "wb"))
                fwrite(mask.data(), 4, mask.size(), f), fclose(f);
        }
    }
    obs_enter_graphics();
    out.clear();
    obs_leave_graphics();
    test_room(card);
}

// The release SDK has no renderer. Build this sheet with libobs and ship it in the module.
static void thumbnails(const char *file)
{
    open();
    constexpr int columns = 8, side = face::tile;
    constexpr int count = int(std::size(face::looks) + std::size(face::effects));
    QImage sheet(columns * side, ((count + columns - 1) / columns) * side, QImage::Format_RGB32);
    sheet.fill(Qt::black);
    QPainter painter(&sheet);
    int index = 0;
    auto draw = [&](const face::Drawn &entry) {
        auto image = face::thumbnail(face::design(face::Json::parse(entry.text), {}, {}, -1));
        painter.drawImage(index % columns * side, index / columns * side, image);
        ++index;
    };
    for (auto &look : face::looks)
        draw(look);
    for (auto &effect : face::effects)
        draw(effect);
    painter.end();
    check(sheet.save(QString::fromUtf8(file)), "write gallery previews");
}

int main(int argc, char **argv)
{
    std::string part = argc > 1 ? argv[1] : "";
    // For measuring what the graphics card saves.
    face::on_card = !getenv("STREAMERZ_FACE_NO_CARD");
    if (part == "check" || part == "render")
        return author(argc, argv);
    if (part == "cameras")
        return argc > 2 ? cameras::hiccup() : cameras::soak();
    if (part == "sync")
        return in_step::test(argc > 2 && std::string(argv[2]) == "dynamic");
    if (part == "latency" && argc >= 3)
        return latency::test(unsigned(atoi(argv[2])), argc > 3 ? argv[3] : "automatic", argc > 4 ? unsigned(atoi(argv[4])) : 0);
    if (part == "clip")
        return clip::test(argc - 2, argv + 2);
    if (part == "bench")
        return bench(argc - 2, argv + 2);
    Isolated obs(30);
    if (part == "thumbnails" && argc == 3)
        thumbnails(argv[2]);
    else if (part == "looks")
        test_looks(argc > 2 ? argv[2] : nullptr);
    else if (part == "library")
        test_library();
    else if (part == "life")
        test_life();
    else if (part == "effects")
        test_effects(argc > 2 ? argv[2] : nullptr);
    else if (part == "card")
        test_card();
    else if (part == "people")
        test_people(argc > 2 ? argv[2] : nullptr);
    else if (part == "long")
        test_long(argc > 2 ? unsigned(atoi(argv[2])) : 1200);
    else if (part == "previews" && argc > 2)
        draw_previews(argv[2]);
    else if (part == "film" && argc > 2) {
        unsigned one = 1, of = 1;
        check(argc < 4 || (sscanf(argv[3], "%u/%u", &one, &of) == 2 && one && one <= of), "film OUT 1/3");
        film(argv[2], one, of);
    }
    else
        return fprintf(stderr, "looks, life, card, people, long, bench or film\n"), 2;
    close();
    settle();
    check(!alive, "everything ended");
}
