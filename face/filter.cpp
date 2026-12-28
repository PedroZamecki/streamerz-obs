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
#include "thumbnail.h"
#include "../src/memory.h"
#include <obs-frontend-api.h>
#include <obs-websocket-api.h>
#include <util/platform.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif

OBS_DECLARE_MODULE()
#include "lang.h"

namespace face
{
constexpr char id[] = "streamerz_face", title[] = "Streamerz face filters";
constexpr unsigned found_event = Count, lost_event = Count + 1, events_all = (1u << (Count + 2)) - 1, most_layers = 12;
static obs_websocket_vendor vendor;
static void refresh_gallery(bool reload = false);
static void open_gallery(obs_source_t *source);
static void close_gallery();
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
// A design came or went: the open dock and Streamerz read the list again.
static void gallery_changed()
{
    refresh_gallery(true);
    emit("", "gallery");
}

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
    bool fresh = false, restoring = false;
    unsigned pending = 0;
    std::string error;
    Told told;
    // The camera it is on, and its shortcuts there: the fixed ones, and one for each imported effect (standalone.h).
    obs_source_t *keysOn = nullptr;
    std::vector<obs_hotkey_id> keys;
    std::map<std::string, obs_hotkey_id> shots;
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
                if (!l.started && std::none_of(next.begin(), next.end(), [&](auto &n) { return n.key == l.key; })) {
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
        for (auto &l : layers) {
            if (l.started)
                l.elapsed = float(double(now > l.started ? now - l.started : 0) * 1e-9) * l.speed;
            if (!l.left && l.end && now >= l.end)
                l.left = now;
        }
        layers.erase(std::remove_if(layers.begin(), layers.end(), [&](auto &l) { return l.left && (l.started || now - l.left > 300000000); }), layers.end());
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
        if ((worker || full || colored || behind.active()) && (hidden || (layers.empty() && !events && (worker || !keep)))) {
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
        // At once: this filter may live on for a while, and the next one needs the microphone.
        microphone.release();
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
        if (!hides && !back && behind.active())
            behind.clear();
        if (!follow && !holds(now) && worker) {
            obs_queue_task(OBS_TASK_DESTROY, end, worker.release(), false);
            capture.clear();
            for (auto &one : answers)
                one = {};
            shown = {};
            told.costUs = told.hz = told.faces = 0;
        }
        const bool there = std::any_of(shown.begin(), shown.end(), [](auto &f) { return f.here.value > 0; });
        passed = !pass ? 0 : passed ? passed : now;
        if (!sample && !there && !tone && !pass && !depth && !back) {
            displayed = 0;
            return plain();
        }
        bool needsImage = false;
        if (there)
            for (auto &l : layers)
                if (!l.look->bends.empty() || !l.look->paint[1].rgba.empty() || !l.look->paint[2].rgba.empty()) {
                    needsImage = true;
                    break;
                }
        if (!image && !hold && !keeps && !tone && !pass && !back && !needsImage) {
            if (colored) {
                gs_texrender_destroy(colored);
                colored = nullptr;
            }
            if (layers.empty() && !events)
                return plain();
            if (!scene.ready()) {
                fail(now);
                return instead();
            }
            plain();
            if (there) {
                scene.update(layers, shown, dt);
                scene.draw(nullptr, float(w), float(h), shown, layers, light);
            }
            return;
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
        const bool directTone = (tone || pass) && !back && !needsImage;
        if ((tone || pass) && !directTone) {
            image = render(colored, w, h, [&] { scene.toned(raw, tone, pass, double(now - passed) * 1e-9); });
            if (!image) {
                fail(now);
                return instead();
            }
        } else if (colored) {
            gs_texrender_destroy(colored);
            colored = nullptr;
        }
        if (there)
            scene.update(layers, shown, dt);
        if (back && !needsImage) {
            if (!behind.draw_direct(scene, raw, image, w, h, back, now, showAt, quality == Quality::Lightest ? 15 : 0)) {
                fail(now);
                return;
            }
        } else {
            if (back) {
                image = behind.draw(scene, raw, image, w, h, back, now, showAt, quality == Quality::Lightest ? 15 : 0);
                if (!image) {
                    fail(now);
                    return;
                }
            }
            if (directTone) {
                scene.toned(raw, tone, pass, double(now - passed) * 1e-9);
            } else {
                gs_blend_state_push();
                if (back)
                    gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
                sprite(image, w, h);
                gs_blend_state_pop();
            }
        }
        if (there)
            scene.draw(image, float(w), float(h), shown, layers, light);
    }
};
} // namespace face

#include "library.h"
#include "requests.h"
#include "standalone.h"
#include "gallery.h"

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
    info.output_flags = OBS_SOURCE_VIDEO;
    info.get_properties = face::properties;
    info.save = face::save_filter;
    info.get_name = [](void *) -> const char * { return obs_module_text("Title"); };
    info.create = [](obs_data_t *settings, obs_source_t *s) -> void * {
        auto f = new face::Filter(s);
        proc_handler_add(obs_source_get_proc_handler(s), "void face_control(ptr request)", face::control, f);
        signal_handler_connect(obs_source_get_signal_handler(s), "enable", [](void *, calldata_t *) { face::refresh_gallery(); }, nullptr);
        if (obs_data_has_user_value(settings, "layers"))
            face::change(*f, "restore", settings);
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
    info.filter_add = [](void *data, obs_source_t *parent) {
        face::shortcuts(*static_cast<face::Filter *>(data), parent);
        face::refresh_gallery();
    };
    info.filter_remove = [](void *data, obs_source_t *parent) {
        auto f = static_cast<face::Filter *>(data);
        face::no_shortcuts(*f);
        f->removed(parent);
        face::refresh_gallery();
    };
    info.destroy = [](void *data) {
        auto f = static_cast<face::Filter *>(data);
        face::no_shortcuts(*f);
        obs_enter_graphics();
        f->stop();
        obs_leave_graphics();
        delete f;
    };
    obs_register_source(&info);
    // Before OBS loads a scene: the shortcuts of imported effects must be there to get their keys back. What a crash
    // left is put right on the way, and deleted on OBS's own thread for that.
    face::imported();
    obs_queue_task(OBS_TASK_DESTROY, [](void *) { face::sweep(); }, nullptr, false);
    return true;
}
void obs_module_unload()
{
    face::close_gallery();
    obs_enter_graphics();
    face::stop_trying();
    face::Scene::forget();
    obs_leave_graphics();
}
void obs_module_post_load()
{
    face::register_gallery();
    face::vendor = obs_websocket_register_vendor("streamerz-face");
    if (!face::vendor || !obs_websocket_vendor_register_request(face::vendor, "filter", face::request, nullptr))
        blog(LOG_WARNING, "Streamerz face filters could not register with obs-websocket");
}
