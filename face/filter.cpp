// SPDX-License-Identifier: GPL-2.0-or-later
#include "capture.h"
#include "pace.h"
#include "microphone.h"
#include "watch.h"
#include "design.h"
#include "behind.h"
#include "inference.h"
#include "looks.h"
#include "preview.h"
#include "../src/memory.h"
#include <obs-websocket-api.h>
#include <util/platform.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif

OBS_DECLARE_MODULE()

namespace face
{
constexpr char id[] = "streamerz_face", title[] = "Streamerz face filters";
constexpr unsigned found_event = Count, lost_event = Count + 1, events_all = (1u << (Count + 2)) - 1, most_layers = 12;
static obs_websocket_vendor vendor;
static Factory factory = cpu_tracker;
static bool on_card = true;
// Tests move the time by hand, and tick when they draw.
static bool by_hand = false;
static uint64_t (*clock_ns)() = os_gettime_ns;
// All that ever leaves about a face: which camera, and one word.
static void (*emit)(const char *source, const char *what) = [](const char *source, const char *what) {
    if (!vendor)
        return;
    auto event = obs_data_create();
    obs_data_set_string(event, "source", source);
    obs_websocket_vendor_emit_event(vendor, what, event);
    obs_data_release(event);
};

// What was asked for. Read by the graphics thread when it can, never waited for.
struct Wanted {
    std::vector<Layer> layers;
    unsigned faces = 1, events = 0;
    Quality quality = Quality::Automatic;
    unsigned maxMs = 70, smoothing = 50;
    bool repair = false, sway = false;
};
struct Told {
    std::atomic<unsigned> costUs{0}, hz{0}, faces{0}, delayMs{0};
    // Of the last pictures shown with a face, how many had it found in that very picture.
    std::atomic<unsigned> pictures{0}, exact{0};
    std::atomic<bool> retrying{false};
};

static void end(void *worker)
{
    delete static_cast<Worker *>(worker);
#ifdef __GLIBC__
    // The models go with it: give their memory back to the system too.
    malloc_trim(0);
#endif
}

// Set only during the nested render of a private copy, on the graphics thread.
static thread_local obs_source_t *copying;

struct Filter {
    obs_source_t *self;
    std::mutex lock;
    Wanted wanted;
    bool fresh = false;
    Told told;
    // A filter that is only there to measure goes by itself. One that left the camera can't take a request any more.
    uint64_t stays = 0;
    bool transient = false, leaving = false;
    Microphone microphone;
    Watch watch;
    Flush flush;

    // Only for the graphics thread from here.
    std::vector<Layer> layers;
    unsigned faces = 1, events = 0;
    Quality quality = Quality::Automatic;
    unsigned maxMs = 70, smoothing = 50;
    bool repair = false, sway = false;
    std::unique_ptr<Worker> worker;
    // The last answers, the newest at `newest`: the picture that is shown may be older than what is known by now.
    Result answers[4];
    unsigned newest = 0;
    Capture capture;
    Scene scene;
    Behind behind;
    gs_texrender_t *full = nullptr, *colored = nullptr;
    // The camera's last pictures, the newest first. One is kept for each picture of delay, and one more to stay on for
    // a moment when the next has no answer yet.
    static constexpr unsigned most = 3;
    gs_texrender_t *history[most + 1]{};
    uint64_t stamp[most + 1]{}, displayed = 0, shown_time = 0;
    unsigned repeats = 0;
    uint64_t previous = 0, tickAt = 0, worn = 0, judged = 0;
    // The time of the picture OBS picked, plus one. 0 for a source that draws itself, and until a camera's next one.
    // OBS picks just before it draws, and asking for the picture (obs_source_get_frame) would take it from the camera.
    uint64_t picture = 0, seen_at = 0, moved_by = 0;
    Pace pace;
    // The same on a clock that never goes back, also when the camera is opened again.
    uint64_t moment(uint64_t now)
    {
        if (!picture)
            return seen_at = now;
        if (picture < seen_at)
            moved_by += seen_at - picture + obs_get_frame_interval_ns();
        seen_at = picture;
        return picture + moved_by;
    }
    void forget_history()
    {
        for (auto &buffer : history) {
            gs_texrender_destroy(buffer);
            buffer = nullptr;
        }
        for (auto &t : stamp)
            t = 0;
        displayed = 0;
        told.delayMs = 0;
        microphone.delay(0);
    }
    std::array<Shown, limit> shown{};
    std::map<std::string, Fade> tones;
    uint64_t passed = 0; // when the pass over the whole picture began, or 0
    unsigned w = 0, h = 0, active = 0;
    float light = .5f;
    uint64_t retry = 0, delay = 0, last = 0, asked_at = 0;
    unsigned answered = 0;
    explicit Filter(obs_source_t *s) : self(s) {}
#ifdef _WIN32
    bool watching = false, again = false;
    void watch_device()
    {
        if (watching)
            return;
        gs_device_loss callbacks{};
        callbacks.device_loss_release = [](void *data) {
            auto f = static_cast<Filter *>(data);
            f->capture.lost();
            f->behind.lost();
            for (auto &t : f->stamp)
                t = 0;
            f->displayed = 0;
            f->again = true;
        };
        callbacks.device_loss_rebuild = [](void *, void *) {};
        callbacks.data = this;
        gs_register_loss_callbacks(&callbacks);
        watching = true;
    }
#endif

    // A look that ends and one that comes soon after leave the camera and the sound where they are.
    bool holds(uint64_t now) const { return pace.depth && now - worn < 60000000000; }
    void stop(bool keepDelay = false)
    {
#ifdef _WIN32
        if (watching)
            gs_unregister_loss_callbacks(this);
        watching = false;
#endif
        if (worker)
            // Its end may take the rest of a look: that is waited for on OBS's thread for it, never here.
            obs_queue_task(OBS_TASK_DESTROY, end, worker.release(), false);
        for (auto &one : answers)
            one = {};
        active = 0;
        previous = asked_at = shown_time = judged = 0;
        answered = repeats = 0;
        shown = {};
        if (!keepDelay) {
            tickAt = 0;
            pace = {};
            forget_history();
            gs_texrender_destroy(full);
            full = nullptr;
        }
        capture.clear();
        behind.clear();
        scene.clear();
        gs_texrender_destroy(colored);
        colored = nullptr;
        told.costUs = told.hz = told.faces = 0;
    }
    void fail(uint64_t now)
    {
        stop();
        delay = delay ? std::min<uint64_t>(delay * 2, 60000000000) : 1000000000;
        retry = now + delay;
        told.retrying = true;
    }

    // Takes over what was asked for. What was taken off leaves softly.
    void sync(uint64_t now)
    {
        if (std::unique_lock guard(lock, std::try_to_lock); guard && fresh) {
            fresh = false;
            auto next = wanted.layers;
            for (auto &l : layers)
                if (std::none_of(next.begin(), next.end(), [&](auto &n) { return n.key == l.key; })) {
                    next.push_back(l);
                    next.back().left = l.left ? l.left : now;
                }
            layers = std::move(next);
            faces = wanted.faces;
            events = wanted.events;
            if (quality != wanted.quality || maxMs != wanted.maxMs)
                pace = {};
            quality = wanted.quality;
            maxMs = wanted.maxMs;
            smoothing = wanted.smoothing;
            sway = wanted.sway;
            repair = wanted.repair;
            retry = delay = 0;
            told.retrying = false;
        }
        for (auto &l : layers)
            if (!l.left && l.end && now >= l.end)
                l.left = now;
        layers.erase(std::remove_if(layers.begin(), layers.end(), [&](auto &l) { return l.left && now - l.left > 300000000; }), layers.end());
        // A tone fades by its layer's name: forget those that are gone.
        for (auto it = tones.begin(); it != tones.end();)
            it = std::any_of(layers.begin(), layers.end(), [&](auto &l) { return l.key == it->first; }) ? std::next(it) : tones.erase(it);
    }
    bool tracks() const
    {
        bool any = events != 0;
        for (auto &l : layers)
            any |= follows(*l.look) || l.picture;
        return any;
    }
    static bool follows(const Look &l)
    {
        return l.reach > 0 || !l.bends.empty() || !l.magic.empty() || l.when >= 0 ||
               std::any_of(l.paint.begin(), l.paint.end(), [](auto &c) { return !c.rgba.empty(); });
    }

    void tick()
    {
        auto now = clock_ns();
        sync(now);
        auto parent = obs_filter_get_parent(self);
        if (parent) {
            watch.sample(now, picture, obs_get_lagged_frames());
            if (repair && watch.slow >= 2) {
                watch.slow = 0;
                flush.asked = true;
            }
            std::unique_lock guard(lock, std::try_to_lock);
            if (guard && !leaving)
                flush.step(parent, watch, now);
            if (guard && transient && now >= stays && !flush.going) {
                leaving = true;
                guard.unlock();
                obs_source_filter_remove(parent, self);
                return;
            }
        }
        if (!layers.empty())
            worn = now;
        const bool hidden = !obs_source_enabled(self) || !parent || !obs_source_showing(parent) || now > last + 500000000;
        const bool keep = !hidden && holds(now);
        if ((worker || full) && (hidden || (layers.empty() && !events && (worker || !keep)))) {
            obs_enter_graphics();
            stop(keep);
            obs_leave_graphics();
        }
    }
    // Taken off the camera, by whoever.
    void removed(obs_source_t *parent)
    {
        std::lock_guard guard(lock);
        leaving = true;
        flush.restore(parent);
    }

    Result &result() { return answers[newest]; }
    const Result *about(uint64_t time) const
    {
        for (auto &one : answers)
            if (one.time && one.time == time)
                return &one;
        return nullptr;
    }
    // False while the worker is on a picture.
    bool read(uint64_t budget = 0)
    {
        const unsigned next = (newest + 1) % std::size(answers);
        const auto time = answers[next].time = result().time;
        const bool idle = worker->read(answers[next], budget);
        if (answers[next].time != time || answers[next].failed) {
            newest = next;
            ++answered;
        } else {
            answers[next].time = 0;
        }
        return idle;
    }
    // Waits for the answer about the picture that was just taken. False when the card failed.
    bool answer(uint64_t until)
    {
        auto left = [&] {
            auto t = clock_ns();
            return t < until ? until - t : 0;
        };
        // The last one first: the worker takes one at a time.
        if (!read(left()))
            return true;
        if (auto ns = left())
            capture.fence.wait(ns);
        if (!capture.poll(*worker, clock_ns()))
            return false;
        if (!capture.staged)
            read(left());
        return true;
    }

    void edges(unsigned next)
    {
        auto fire = next & ~active;
        if (active >> found_event & 1 && !(next >> found_event & 1))
            fire |= 1u << lost_event;
        active = next;
        fire &= events;
        auto parent = obs_source_get_name(obs_filter_get_parent(self));
        for (unsigned i = 0; fire && i < Count + 2; ++i)
            if (fire >> i & 1)
                emit(parent, i < Count ? names[i] : i == found_event ? "found" : "lost");
    }

    // Brings each face to this moment, and lets what sways on it follow behind.
    unsigned move(uint64_t now, float dt)
    {
        unsigned seen = 0, count = 0;
        // Its own answer, or else the last one before it.
        auto own = about(now);
        for (unsigned i = 0; !own && i < std::size(answers); ++i) {
            auto &one = answers[(newest + std::size(answers) - i) % std::size(answers)];
            if (one.time && one.time <= now)
                own = &one;
        }
        auto &from = own ? *own : result();
        for (unsigned i = 0; i < limit; ++i) {
            auto &m = from.tracks[i];
            auto &f = shown[i];
            const bool here = i < faces && m.serial && (m.time > now ? m.time - now : now - m.time) < 300000000;
            f.here.step(here, dt, here ? .12f : .1f);
            f.active = here ? m.active : 0;
            if (!here) {
                if (!m.serial && f.here.value > 0)
                    f.pose = m.leave(f.pose, dt);
                f.serial = 0;
                continue;
            }
            seen |= 1u << found_event | m.active;
            ++count;
            f.pose = m.head(now);
            for (unsigned k = 0; k < points; ++k)
                f.on[k] = m.on(k);
            f.width = std::clamp((f.on[356] - f.on[127]).length() / (canonical(356) - canonical(127)).length(), .9f, 1.12f);
            auto top = f.pose.at({0, 10, 0});
            if (f.serial != m.serial) {
                f.serial = m.serial;
                f.last = top;
                f.swing = f.speed = {};
            }
            if (!sway) {
                f.swing = f.speed = {};
                f.last = top;
                continue;
            }
            // A soft spring between the head and what hangs on it.
            auto moved = (top - f.last) * (1 / f.pose.scale);
            f.last = top;
            f.swing = f.swing - Point{moved.x, -moved.y, moved.z};
            for (int k = 0; k < 4; ++k) {
                f.speed = f.speed + (f.swing * -190.f - f.speed * 13.f) * (dt / 4);
                f.swing = f.swing + f.speed * (dt / 4);
            }
            if (f.swing.length() > 2.5f)
                f.swing = f.swing * (2.5f / f.swing.length());
        }
        told.faces = count;
        return seen;
    }

    // What the looks do to the whole picture and to the room, each as far as it has faded in.
    struct Whole {
        Tone tone;
        PixelPass pass;
        Backdrop back;
    };
    Whole whole(uint64_t now, float dt)
    {
        Whole all;
        for (auto &l : layers) {
            auto &look = *l.look;
            if (!look.tone && !look.behind && !look.shader)
                continue;
            auto &fade = tones[l.key];
            // Starts once the model is there, so that nobody is gone for a moment. It never waits long.
            const bool ready = !look.behind || fade.value > 0 || behind.settled(now);
            fade.step(ready && !l.left && (look.when < 0 || (active >> look.when & 1)), dt, .25f);
            const float k = fade.soft() * l.options.opacity;
            if (look.shader && k > 0) {
                all.pass = look.shader;
                all.pass.strength = k;
            }
            auto &to = all.tone;
            auto &t = look.tone;
            to = {to.gray + t.gray * k, to.warm + t.warm * k, to.contrast + t.contrast * k, to.bright + t.bright * k, to.edge + t.edge * k};
            all.back = all.back.with(look.behind, k);
        }
        return all;
    }

    // The tracker on its own thread, with the graphics card when it can.
    bool hire()
    {
        try {
            auto card = on_card && factory == cpu_tracker ? Card::shared() : nullptr;
            if (card && card->failed())
                card = nullptr;
            capture.card = card;
            worker = std::make_unique<Worker>(factory, [card] {
                if (card)
                    card->make();
            });
            return true;
        } catch (...) {
            return false;
        }
    }

    // How many pictures back the one to show is. Until the due one has its answer, the last one that has one stays on.
    unsigned due(unsigned depth, uint64_t at, bool advance, unsigned cap, bool each)
    {
        const auto time = [&](unsigned i) { return i ? stamp[i - 1] : at; };
        unsigned slot = depth;
        while (slot && (!time(slot) || (!picture && at - time(slot) > 250000000)))
            --slot;
        if (!each || !result().time)
            return slot;
        const bool there = about(time(slot)), glued = quality == Quality::Glued;
        // Once for each picture of the camera, when it is due: OBS may show one twice.
        if (depth && advance && slot == depth && answered > 15 && time(slot) != judged) {
            judged = time(slot);
            pace.held(there, cap);
        }
        if (!there && (glued || !pace.late) && repeats < (glued ? 8 : cap ? 3 : 1))
            for (unsigned i = slot + 1; i <= depth + 1 && time(i) && time(i) >= shown_time; ++i)
                if (about(time(i)))
                    return i;
        return slot;
    }

    void draw(obs_source_t *camera = nullptr, unsigned width = 0, unsigned height = 0)
    {
        auto now = clock_ns();
        auto target = camera ? camera : obs_filter_get_target(self);
        auto parent = camera ? camera : obs_filter_get_parent(self);
        if (!camera && copying && parent == copying)
            return obs_source_skip_video_filter(self);
        auto plain = [&] {
            if (!camera) {
                // Somebody may have taken it off in OBS while this waited for the tracker.
                if (obs_filter_get_parent(self) && obs_filter_get_target(self))
                    obs_source_skip_video_filter(self);
                return;
            }
            copying = camera;
            gs_projection_push();
            gs_ortho(0, float(obs_source_get_width(camera)), 0, float(obs_source_get_height(camera)), -100, 100);
            obs_source_video_render(camera);
            gs_projection_pop();
            copying = nullptr;
        };
        // What hides the room never shows it because something else went wrong.
        const bool hides = std::any_of(layers.begin(), layers.end(), [](auto &l) { return bool(l.look->behind); });
        auto instead = [&] {
            if (!hides)
                plain();
        };
        const bool follow = tracks() && now >= retry;
        if ((layers.empty() && !tracks() && !holds(now)) || !target || !parent || !obs_source_showing(parent) || (now < retry && !hides))
            return plain();
        auto tw = camera ? width : obs_source_get_width(target), th = camera ? height : obs_source_get_height(target);
        if (w != tw || h != th) {
            stop();
            w = tw;
            h = th;
        }
        if (!w || !h)
            return plain();
        // A source shown twice is drawn twice in a frame; time passes once.
        float dt = last && now > last ? std::min(float(now - last) * 1e-9f, .1f) : 0;
        if (dt > 0 && dt < .002f)
            dt = 0;
        else
            last = now;
        const auto at = moment(now);
        const auto period = picture ? obs_get_frame_interval_ns() : 0;
        const auto tick = picture ? obs_get_video_frame_time() : now;
        const auto until = Pace::deadline(now, tick, period);
        const bool timed = picture && quality != Quality::Lightest && !layers.empty();
        const auto cap = quality == Quality::Fastest || quality == Quality::Lightest ? 0u
                         : quality == Quality::Glued                                 ? most
                                                                                     : Pace::allowed(period, maxMs, most);
        // Every picture is looked at, unless the processor does the work and can't keep up with the camera.
        const auto each = [&] {
            const auto fps = period ? (1000000000 + period / 2) / period : 0;
            return timed && (quality != Quality::Automatic || (capture.card && !capture.card->failed()) ||
                             result().rate.hz() >= (watch.fps ? std::min<uint64_t>(watch.fps.load(), fps) : fps));
        };
        // Nothing is drawn for a word alone, so it delays nothing.
        pace.depth = layers.empty() && !holds(now) ? 0 : std::min(pace.depth, cap);
        bool sample = false;
#ifdef _WIN32
        // A new device: the models are made again on it.
        if (std::exchange(again, false))
            stop();
        if (follow || hides)
            watch_device();
#endif
        if (follow) {
            if (!worker && !hire()) {
                fail(now);
                return instead();
            }
            bool idle = read();
            const bool staged = capture.staged != 0;
            // Held back, the last picture had a whole picture of time already. What little is missing is waited for.
            const bool wait = timed && pace.depth && staged && idle && tick != tickAt;
            if (wait && clock_ns() < until)
                capture.fence.wait(until - clock_ns());
            if (result().failed || !capture.poll(*worker, now, !idle)) {
                fail(now);
                return instead();
            }
            if (wait && !capture.staged)
                idle = read(clock_ns() < until ? capture.counted ? std::min<uint64_t>(until - clock_ns(), 1500000) : 0 : 0);
            // Too slow for every picture: whether the last one that was looked at has its answer.
            if (timed && pace.depth && asked_at && tick != tickAt && !each())
                pace.held(result().time >= asked_at, cap);
            // The worker may still be on the last picture: this one waits on the card for it.
            sample = !capture.staged && (each() || (idle && at >= capture.next)) && at != previous && !capture.waiting();
            if (auto &result = this->result(); result.time) {
                retry = delay = 0;
                told.retrying = false;
                told.costUs = result.costUs;
                told.hz = each() ? unsigned(std::min<uint64_t>(watch.fps ? watch.fps.load() : 60, (1000000000 + period / 2) / period))
                                 : result.rate.target(quality, result.card, result.calm());
            }
        }
        light += ((result().light > 0 ? result().light : .5f) - light) * std::min(1.f, dt * 3);
        const bool itself = !picture && !(obs_source_get_output_flags(parent) & OBS_SOURCE_ASYNC);
        unsigned depth = !follow && !holds(now) ? 0 : picture ? pace.depth : itself && quality == Quality::Glued ? 2 : 0;
        const bool keeps = depth != 0 || (follow && each());
        if (!keeps && displayed)
            forget_history();
        const bool advance = picture ? tickAt != tick : now != displayed && (!displayed || dt > 0);
        if (keeps && advance) {
            // The one that is no longer needed is drawn over.
            std::rotate(history, history + depth, history + depth + 1);
            std::copy_backward(stamp, stamp + depth, stamp + depth + 1);
            std::swap(full, history[0]);
            stamp[0] = displayed;
            displayed = at;
        }
        tickAt = tick;
        // One picture of OBS is always as long, however unevenly the camera's come. So is what the sound waits.
        auto lag = picture ? period * depth : depth && stamp[depth - 1] ? at - stamp[depth - 1] : 0;
        microphone.delay(lag);
        told.delayMs = unsigned((lag + 500000) / 1000000);

        gs_texture_t *image = nullptr;
        if (sample) {
            previous = at;
            image = render(full, w, h, [&] { plain(); });
            bool expressions = (events & ((1u << Count) - 1)) != 0;
            for (auto &l : layers)
                expressions |= l.look->expressions();
            bool gpu = capture.card && capture.card->ready();
            auto rate = result().rate.target(quality, gpu, result().calm());
            if (!image || !scene.ready() || !capture.take(scene, image, w, h, at, result(), faces, expressions, rate, now, smoothing)) {
                fail(now);
                return instead();
            }
            asked_at = at;
            // Held back, the shown picture has its answer already: this one only tells whether that is still needed.
            if (timed && !capture.waiting() && pace.waits()) {
                if (!answer(until)) {
                    fail(now);
                    return instead();
                }
                // The first ones are slow: the models and the card are just waking up.
                if (answered > 15)
                    pace.waited(result().time == at, cap);
            }
        }
        const unsigned slot = due(depth, at, advance, cap, follow && each());
        const uint64_t showAt = slot ? stamp[slot - 1] : at;
        if (advance)
            repeats = showAt == shown_time && at != shown_time ? repeats + 1 : 0;
        const bool hold = slot != 0;
        auto seen = move(showAt, dt);
        if (follow && shown_time != showAt && (seen >> found_event & 1)) {
            told.exact += about(showAt) != nullptr;
            // Older ones count for less and less, so this says how it goes now.
            if (++told.pictures == 600) {
                told.exact = told.exact / 2;
                told.pictures = 300;
            }
        }
        shown_time = showAt;
        if (camera)
            active = seen;
        else
            edges(seen);
        if (hides)
            behind.warm(now);
        const auto effects = whole(now, dt);
        auto &tone = effects.tone;
        auto &pass = effects.pass;
        auto &back = effects.back;
        const bool there = std::any_of(shown.begin(), shown.end(), [](auto &f) { return f.here.value > 0; });
        passed = !pass ? 0 : passed ? passed : now;
        if (!sample && !there && !tone && !pass && !depth && !back) {
            displayed = 0;
            return plain();
        }
        if (!image)
            image = render(full, w, h, [&] { plain(); });
        if (image && layers.empty() && !events)
            return sprite(hold ? gs_texrender_get_texture(history[slot - 1]) : image, w, h);
        if (!image || !scene.ready()) {
            fail(now);
            return instead();
        }
        if (hold)
            image = gs_texrender_get_texture(history[slot - 1]);
        auto raw = image;
        if (tone || pass) {
            image = render(colored, w, h, [&] { scene.toned(raw, tone, pass, double(now - passed) * 1e-9); });
            if (!image) {
                fail(now);
                return instead();
            }
        }
        if (back) {
            image = behind.draw(scene, raw, image, w, h, back, now, showAt, quality == Quality::Lightest ? 15 : 0);
            if (!image) {
                fail(now);
                return;
            }
        }
        if (there)
            scene.update(layers, shown, dt);
        gs_blend_state_push();
        if (back)
            gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
        sprite(image, w, h);
        gs_blend_state_pop();
        if (there)
            scene.draw(image, float(w), float(h), shown, layers, light);
    }
};

static bool number(obs_data_t *in, const char *key, long long def, long long low, long long high, long long &out)
{
    out = obs_data_has_user_value(in, key) ? obs_data_get_int(in, key) : def;
    return out >= low && out <= high;
}

static const std::vector<std::pair<std::string, std::string>> &gallery()
{
    static const auto all = [] {
        std::vector<std::pair<std::string, std::string>> out;
        for (auto &[name, text] : looks)
            out.emplace_back(name, text);
        return out;
    }();
    return all;
}

// A picture file, opened by OBS's own image source.
static obs_source_t *image(const std::string &file)
{
    auto settings = obs_data_create();
    obs_data_set_string(settings, "file", file.c_str());
    auto source = os_file_exists(file.c_str()) ? obs_source_create_private("image_source", "Streamerz face picture", settings) : nullptr;
    obs_data_release(settings);
    if (source && !obs_source_get_width(source)) {
        obs_source_release(source);
        source = nullptr;
    }
    return source;
}

// Checks a whole layer before anything changes. The reason is for the person who wrote the look.
static bool read_layer(obs_data_t *in, Layer &layer, std::string &why)
{
    long long size, x, y, angle, opacity, color, seconds;
    if (!number(in, "size", 100, 10, 300, size) || !number(in, "x", 0, -200, 200, x) || !number(in, "y", 0, -200, 200, y) ||
        !number(in, "angle", 0, -180, 180, angle) || !number(in, "opacity", 100, 0, 100, opacity) ||
        !number(in, "color", -1, -1, 0xffffff, color) || !number(in, "seconds", 0, 0, 3600, seconds)) {
        why = "a number is out of bounds";
        return false;
    }
    layer.options = {float(size) / 100, float(x) / 100, float(y) / -100, float(angle), float(opacity) / 100,
                     color < 0 ? -1 : int(color >> 16 | (color & 0xff00) | (color & 255) << 16)};
    layer.end = seconds ? clock_ns() + uint64_t(seconds) * 1000000000 : 0;
    std::string look = obs_data_get_string(in, "look"), art = obs_data_get_string(in, "art"), picture = obs_data_get_string(in, "picture"),
                file = obs_data_get_string(in, "file"), model = obs_data_get_string(in, "model");
    std::string path = obs_data_get_string(in, "design");
    layer.key = obs_data_get_string(in, "key");
    if (look.empty() + art.empty() + picture.empty() + file.empty() + model.empty() + path.empty() != 5 || layer.key.size() > 64 || art.size() > 65536) {
        why = "give one of look, art, model, design, picture or file";
        return false;
    }
    if (layer.key.empty())
        layer.key = !look.empty() ? look : !path.empty() ? "design" : !art.empty() ? "art" : !model.empty() ? "model" : "picture";
    layer.asked = obs_data_get_json(in);
    try {
        if (!model.empty()) {
            auto look = std::make_shared<Look>();
            Json on;
            on.text = obs_data_get_string(in, "on");
            if (!on.text.empty())
                on.kind = Json::Text;
            look->on = Anchor::read(on, "eyes");
            Glb{}.load(*look, asset_bytes(model, 8 * 1024 * 1024), 100, look->on.still());
            layer.look = std::move(look);
            return true;
        }
        if (!picture.empty() || !file.empty()) {
            auto source = file.empty() ? obs_get_source_by_name(picture.c_str()) : image(file);
            if (source && !strcmp(obs_source_get_unversioned_id(source), "image_source"))
                layer.picture.reset(obs_source_get_weak_source(source), obs_weak_source_release);
            if (file.empty())
                obs_source_release(source);
            else if (source)
                // Shown while it is on a face, so that an animated one plays.
                obs_source_inc_showing(source), layer.own.reset(source, [](obs_source_t *s) {
                    obs_source_dec_showing(s);
                    obs_source_release(s);
                });
            if (!layer.picture) {
                why = file.empty() ? "no image source has that name" : "that picture can't be opened";
                return false;
            }
            auto plain = std::make_shared<Look>();
            Json place;
            std::string on = obs_data_get_string(in, "on");
            if (!on.empty()) {
                place.kind = Json::Text;
                place.text = on;
            }
            plain->on = Anchor::read(place, "nose");
            layer.look = plain;
            return true;
        }
        if (!look.empty()) {
            for (auto &[name, text] : gallery())
                if (name == look)
                    art = text;
            if (art.empty()) {
                why = "there is no such look";
                return false;
            }
        }
        Json values;
        if (obs_data_has_user_value(in, "values")) {
            std::unique_ptr<obs_data_t, decltype(&obs_data_release)> data(obs_data_get_obj(in, "values"), obs_data_release);
            if (!data)
                throw std::runtime_error("values must be an object");
            std::string text = obs_data_get_json(data.get());
            if (text.size() > 4096)
                throw std::runtime_error("give at most 4096 bytes of values");
            values = Json::parse(text);
        }
        layer.look = std::make_shared<Look>(path.empty() ? design(Json::parse(art), {}, values, layer.options.dye)
                                                         : design_file(path, values, layer.options.dye));
        if (layer.look->behind && !(on_card && Behind::able())) {
            why = "this graphics card can't tell people from the room";
            return false;
        }
        return true;
    } catch (const std::exception &e) {
        why = e.what();
        return false;
    }
}

struct Request {
    std::string op, key, mic;
    bool sync = false, created = false, gone = false;
    std::vector<Layer> layers;
    int faces = 0, events = -1, quality = -1, repair = -1, sway = -1;
    long long maxMs = -1, smoothing = -1;
    obs_data_t *out;
};

static void control(void *data, calldata_t *params)
{
    auto &f = *static_cast<Filter *>(data);
    auto request = static_cast<Request *>(calldata_ptr(params, "request"));
    if (!request)
        return;
    std::lock_guard guard(f.lock);
    if ((request->gone = f.leaving))
        return;
    auto &all = f.wanted.layers;
    auto now = clock_ns();
    all.erase(std::remove_if(all.begin(), all.end(), [&](auto &l) { return l.end && now >= l.end; }), all.end());
    auto next = request->op == "set" ? request->layers : all;
    if (request->op == "add")
        for (auto &l : request->layers) {
            auto old = std::find_if(next.begin(), next.end(), [&](auto &n) { return n.key == l.key; });
            if (old == next.end())
                next.push_back(l);
            else
                *old = l;
        }
    if (request->op == "remove")
        next.erase(std::remove_if(next.begin(), next.end(), [&](auto &l) { return l.key == request->key; }), next.end());
    if (next.size() > most_layers) {
        obs_data_set_string(request->out, "state", "invalid");
        obs_data_set_string(request->out, "why", "too many looks at once");
        return;
    }
    if (request->op == "watch" || request->op == "catch_up") {
        f.stays = now + 4000000000ull;
        f.transient |= request->created;
        if (request->op == "catch_up") {
            f.watch.dropped = false;
            f.flush.asked = true;
        }
    } else if (request->op != "status") {
        f.transient = false;
        all = next;
        if (request->faces)
            f.wanted.faces = unsigned(request->faces);
        if (request->events >= 0)
            f.wanted.events = unsigned(request->events);
        if (request->quality >= 0)
            f.wanted.quality = Quality(request->quality);
        if (request->maxMs >= 0)
            f.wanted.maxMs = unsigned(request->maxMs);
        if (request->smoothing >= 0)
            f.wanted.smoothing = unsigned(request->smoothing);
        if (request->sway >= 0)
            f.wanted.sway = request->sway;
        if (request->repair >= 0)
            f.wanted.repair = request->repair;
        // A microphone that is gone takes no look off: the answer says so.
        if (request->sync)
            f.microphone.set(request->mic);
        f.fresh = true;
    }
    auto list = obs_data_array_create();
    for (auto &l : all) {
        auto item = obs_data_create_from_json(l.asked.c_str());
        if (!item)
            item = obs_data_create();
        obs_data_set_string(item, "key", l.key.c_str());
        obs_data_set_int(item, "left", l.end ? (long long)((l.end - now + 999999999) / 1000000000) : 0);
        obs_data_array_push_back(list, item);
        obs_data_release(item);
    }
    obs_data_set_array(request->out, "layers", list);
    obs_data_array_release(list);
    obs_data_set_string(request->out, "state", f.told.retrying ? "retrying" : "ready");
    obs_data_set_int(request->out, "workerUs", f.told.costUs);
    obs_data_set_int(request->out, "rate", f.told.hz);
    obs_data_set_string(request->out, "quality", qualities[unsigned(f.wanted.quality)]);
    obs_data_set_int(request->out, "delayMs", f.told.delayMs);
    obs_data_set_int(request->out, "faces", f.told.faces);
    obs_data_set_int(request->out, "pictures", f.told.pictures);
    obs_data_set_int(request->out, "exact", f.told.exact);
    obs_data_set_string(request->out, "mic", f.microphone.state());
    if (f.watch.known) {
        obs_data_set_int(request->out, "cameraFps", f.watch.fps);
        obs_data_set_int(request->out, "ageMs", f.watch.age);
        obs_data_set_bool(request->out, "ageKnown", f.watch.whole);
        obs_data_set_int(request->out, "obsFps", (long long)((1000000000 + obs_get_frame_interval_ns() / 2) / obs_get_frame_interval_ns()));
        obs_data_set_int(request->out, "late", f.watch.late);
    }
    if (f.watch.dropped)
        obs_data_set_int(request->out, "caughtMs", f.watch.caught);
}

static bool camera(obs_source_t *source)
{
    auto kind = source ? obs_source_get_unversioned_id(source) : nullptr;
    return kind && (!strcmp(kind, "dshow_input") || !strcmp(kind, "v4l2_input") || !strcmp(kind, "pipewire-camera-source"));
}

// The gallery, or one look as the text it is made of: the start of a look of one's own.
static void list_looks(obs_data_t *in, obs_data_t *out)
{
    std::string only = obs_data_get_string(in, "look");
    auto list = obs_data_array_create();
    for (auto &[name, text] : gallery()) {
        if (!only.empty() && only != name)
            continue;
        auto json = Json::parse(text);
        auto item = obs_data_create();
        obs_data_set_string(item, "id", name.c_str());
        obs_data_set_string(item, "group", json["group"].text.c_str());
        if (!only.empty())
            obs_data_set_string(item, "art", text.c_str());
        obs_data_array_push_back(list, item);
        obs_data_release(item);
    }
    obs_data_set_bool(out, "cameraTiming", true);
    obs_data_set_array(out, "looks", list);
    obs_data_array_release(list);
    obs_data_set_string(out, "state", "ready");
}

#include "try_on.h"

// Between two pictures: libobs forgets the filter's camera at once, also under the hands of a filter that is drawing.
static void take_off(obs_source_t *camera, obs_source_t *filter)
{
    obs_enter_graphics();
    obs_source_filter_remove(camera, filter);
    obs_leave_graphics();
}

static void request(obs_data_t *in, obs_data_t *out, void *)
{
    Request call;
    call.op = obs_data_get_string(in, "op");
    call.key = obs_data_get_string(in, "key");
    call.out = out;
    auto refuse = [&](const char *state, const char *why) {
        obs_data_set_string(out, "state", state);
        if (*why)
            obs_data_set_string(out, "why", why);
    };
    if (call.op == "looks")
        return list_looks(in, out);
    const bool checking = call.op == "check";
    const bool off = call.op == "off", write = call.op == "set" || call.op == "add", preview = call.op == "preview";
    const bool trying = call.op == "try_on";
    const bool watch = call.op == "watch" || call.op == "catch_up";
    if (write && obs_data_has_user_value(in, "micUuid")) {
        call.sync = true;
        call.mic = obs_data_get_string(in, "micUuid");
    }
    if (!watch && !off && !checking && !write && !trying && !preview && call.op != "status" && call.op != "remove")
        return refuse("invalid", "an unknown op");
    long long faces, events;
    if (!number(in, "faces", 0, 0, limit, faces) || !number(in, "events", -1, -1, events_all, events))
        return refuse("invalid", "a number is out of bounds");
    if ((write || trying) && ((obs_data_has_user_value(in, "maxDelayMs") && !number(in, "maxDelayMs", -1, 0, 200, call.maxMs)) ||
                  (obs_data_has_user_value(in, "smoothing") && !number(in, "smoothing", -1, 0, 100, call.smoothing))))
        return refuse("invalid", "a tracking setting is out of bounds");
    if (write && obs_data_has_user_value(in, "quality")) {
        std::string mode = obs_data_get_string(in, "quality");
        auto it = std::find(std::begin(qualities), std::end(qualities), mode);
        if (it == std::end(qualities))
            return refuse("invalid", "quality must be automatic, fastest, lightest or glued");
        call.quality = int(it - std::begin(qualities));
    }
    if (write && obs_data_has_user_value(in, "catchUp"))
        call.repair = obs_data_get_bool(in, "catchUp");
    if ((write || trying) && obs_data_has_user_value(in, "sway"))
        call.sway = obs_data_get_bool(in, "sway");
    call.faces = int(faces);
    call.events = int(events);
    if (write || preview || trying || checking) {
        std::string why;
        auto list = obs_data_get_array(in, "layers");
        size_t count = obs_data_array_count(list);
        bool ok = count <= most_layers;
        for (size_t i = 0; ok && i < count; ++i) {
            auto item = obs_data_array_item(list, i);
            Layer layer;
            ok = read_layer(item, layer, why);
            obs_data_release(item);
            call.layers.push_back(std::move(layer));
        }
        obs_data_array_release(list);
        if (!ok)
            return refuse("invalid", why.empty() ? "too many looks at once" : why.c_str());
    }
    if (checking)
        return refuse("ready", "");
    if (preview) {
        long long turn, tilt;
        Preview shot;
        shot.head.studio();
        shot.head.cy = .56f;
        if (!number(in, "turn", 0, -45, 45, turn) || !number(in, "tilt", 0, -30, 30, tilt))
            return refuse("invalid", "a number is out of bounds");
        if (!shot.doing(obs_data_get_string(in, "doing")))
            return refuse("invalid", "an unknown expression");
        shot.head.yaw = float(turn) / 57.29578f;
        shot.head.roll = float(tilt) / 57.29578f;
        auto rgb = shot.draw(call.layers);
        if (rgb.empty())
            return refuse("failed", "");
        obs_data_set_int(out, "size", preview_size);
        obs_data_set_string(out, "rgb", base64(rgb).c_str());
        return refuse("ready", "");
    }
    auto parent = obs_get_source_by_name(obs_data_get_string(in, "source"));
    if (!camera(parent)) {
        obs_source_release(parent);
        return refuse("no_input", "");
    }
    if (trying) {
        auto state = try_on(parent, in, call);
        obs_source_release(parent);
        return refuse(state, "");
    }
    // Again when the one that was there is just going.
    for (unsigned again = 0; again < 2; ++again) {
        auto filter = obs_source_get_filter_by_name(parent, title);
        call.created = call.gone = false;
        if (filter && strcmp(obs_source_get_id(filter), id)) {
            refuse("conflict", "another filter has this name");
        } else if (off) {
            if (filter)
                take_off(parent, filter);
            refuse("ready", "");
        } else {
            if (!filter && (write || watch)) {
                call.created = true;
                filter = obs_source_create_private(id, title, nullptr);
                if (filter)
                    obs_source_filter_add(parent, filter);
            }
            if (!filter) {
                refuse(write || watch ? "failed" : "ready", "");
            } else {
                calldata_t params{};
                calldata_set_ptr(&params, "request", &call);
                if (!proc_handler_call(obs_source_get_proc_handler(filter), "face_control", &params))
                    refuse("failed", "");
                calldata_free(&params);
                if (call.gone) {
                    refuse("failed", "");
                    take_off(parent, filter);
                }
            }
        }
        obs_source_release(filter);
        if (!call.gone)
            break;
    }
    obs_source_release(parent);
}
} // namespace face

const char *obs_module_name()
{
    return face::title;
}
bool obs_module_load()
{
    face::register_audio();
    obs_source_info info{};
    info.id = face::id;
    info.type = OBS_SOURCE_TYPE_FILTER;
    // Only made by a request: nothing for the list of filters in OBS.
    info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CAP_DISABLED;
    info.get_name = [](void *) -> const char * { return face::title; };
    info.create = [](obs_data_t *, obs_source_t *s) -> void * {
        auto f = new face::Filter(s);
        proc_handler_add(obs_source_get_proc_handler(s), "void face_control(ptr request)", face::control, f);
        return f;
    };
    info.filter_video = [](void *data, obs_source_frame *frame) {
        static_cast<face::Filter *>(data)->picture = frame->timestamp + 1;
        return frame;
    };
    info.video_tick = [](void *data, float) {
        if (!face::by_hand)
            static_cast<face::Filter *>(data)->tick();
    };
    info.video_render = [](void *data, gs_effect_t *) { static_cast<face::Filter *>(data)->draw(); };
    info.filter_remove = [](void *data, obs_source_t *parent) { static_cast<face::Filter *>(data)->removed(parent); };
    info.destroy = [](void *data) {
        auto f = static_cast<face::Filter *>(data);
        obs_enter_graphics();
        f->stop();
        obs_leave_graphics();
        delete f;
    };
    obs_register_source(&info);
    return true;
}
void obs_module_unload()
{
    obs_enter_graphics();
    face::stop_trying();
    face::Scene::forget();
    obs_leave_graphics();
}
void obs_module_post_load()
{
    face::vendor = obs_websocket_register_vendor("streamerz-face");
    if (!face::vendor || !obs_websocket_vendor_register_request(face::vendor, "filter", face::request, nullptr))
        blog(LOG_WARNING, "Streamerz face filters could not register with obs-websocket");
}
