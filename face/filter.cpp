// SPDX-License-Identifier: GPL-2.0-or-later
#include "capture.h"
#ifdef STREAMERZ_TRACKER
#include "inference.h"
#endif
#include "picture.h"
#include <obs-websocket-api.h>
#include <util/platform.h>
#include <cstring>

OBS_DECLARE_MODULE()

namespace face
{
constexpr char id[] = "streamerz_face", title[] = "Streamerz face filters";
static obs_websocket_vendor vendor;
// A build without a runner must never guess, or even sample a camera.
#ifdef STREAMERZ_TRACKER
static Factory factory = cpu_tracker;
#else
static Factory factory = nullptr;
#endif

struct Choice {
    Options options;
    Weak picture;
    unsigned point = 1;
    std::string name;
    uint64_t end = 0;
    unsigned events = 0;
};

static bool configure(obs_data_t *in, Choice &choice)
{
    auto &o = choice.options;
    auto number = [&](const char *key, long long def) {
        return obs_data_has_user_value(in, key) ? obs_data_get_int(in, key) : def;
    };
    auto size = number("size", 100), x = number("x", 0), y = number("y", 0), angle = number("angle", 0),
         opacity = number("opacity", 100), tint = number("tint", 0xffffff), faces = number("faces", 1),
         seconds = number("seconds", 0), events = number("events", 0);
    if (size < 10 || size > 300 || x < -200 || x > 200 || y < -200 || y > 200 || angle < -180 || angle > 180 ||
        opacity < 0 || opacity > 100 || tint < 0 || tint > 0xffffff || faces < 1 || faces > limit || seconds < 0 ||
        seconds > 3600 || events < 0 || events > 63)
        return false;
    o.size = float(size) / 100;
    o.x = float(x) / 100;
    o.y = float(y) / 100;
    o.angle = float(angle);
    o.opacity = float(opacity) / 100;
    o.tint = unsigned(tint);
    o.faces = unsigned(faces);
    choice.events = unsigned(events);
    choice.end = seconds ? os_gettime_ns() + uint64_t(seconds) * 1000000000 : 0;
    choice.name = obs_data_get_string(in, "preset");
    if (choice.name == "picture") {
        auto point = number("point", 1);
        if (point < 0 || point >= 478)
            return false;
        choice.point = unsigned(point);
        choice.picture = image_source(obs_data_get_string(in, "picture"));
        return bool(choice.picture);
    }
    if (choice.name.empty() || choice.name.size() > 128)
        return false;
    const auto gallery = parse(artwork);
    std::istringstream list(choice.name);
    std::string key;
    while (std::getline(list, key, ',')) {
        size_t before = o.layers.size();
        for (const auto &l : gallery)
            if (l.id == key) {
                o.layers.push_back(l);
                o.warp |= l.shape == "warp";
            }
        if (o.layers.size() == before || o.layers.size() > 64)
            return false;
    }
    return !o.layers.empty() && choice.name.back() != ',';
}

struct Filter {
    obs_source_t *self;
    std::mutex lock;
    Choice chosen;
    std::unique_ptr<Worker> worker;
    Result result;
    Capture capture;
    Picture picture;
    unsigned w = 0, h = 0, active = 0;
    uint64_t retry = 0, delay = 0, last = 0;
    explicit Filter(obs_source_t *s) : self(s) {}
#ifdef _WIN32
    bool watching = false;
    void watch_device()
    {
        if (!watching) {
            gs_device_loss callbacks{};
            callbacks.device_loss_release = [](void *data) { static_cast<Filter *>(data)->capture.lost(); };
            callbacks.device_loss_rebuild = [](void *, void *) {};
            callbacks.data = this;
            gs_register_loss_callbacks(&callbacks);
            watching = true;
        }
    }
#endif

    void stop()
    {
#ifdef _WIN32
        if (watching) {
            gs_unregister_loss_callbacks(this);
            watching = false;
        }
#endif
        if (worker) {
            // Joining belongs on the destruction queue, even on hide and resize.
            obs_queue_task(OBS_TASK_DESTROY, [](void *p) { delete static_cast<Worker *>(p); }, worker.release(), false);
            result = {};
            active = 0;
        }
        if (picture.buffer || picture.effect)
            picture.clear();
        if (capture.full || capture.small || capture.stage)
            capture.clear();
    }
    void fail(uint64_t now)
    {
        stop();
        delay = delay ? std::min<uint64_t>(delay * 2, 60000000000) : 1000000000;
        retry = now + delay;
    }
    void tick()
    {
        std::unique_lock guard(lock, std::try_to_lock);
        if (!guard)
            return;
        auto now = os_gettime_ns();
        if (chosen.end && now >= chosen.end)
            chosen = {};
        auto parent = obs_filter_get_parent(self);
        if (worker && (chosen.name.empty() || !obs_source_enabled(self) || !parent || !obs_source_showing(parent) ||
                       now > last + 500000000)) {
            obs_enter_graphics();
            stop();
            obs_leave_graphics();
        }
    }

    void edges(unsigned next)
    {
        auto fire = next & ~active;
        if (active & 16 && !(next & 16))
            fire |= 32;
        active = next;
        fire &= chosen.events;
        if (!vendor || !fire)
            return;
        for (unsigned i = 0; i < Count + 2; ++i) {
            if (!(fire & (1u << i)))
                continue;
            auto event = obs_data_create();
            obs_data_set_string(event, "source", obs_source_get_name(obs_filter_get_parent(self)));
            obs_websocket_vendor_emit_event(vendor, i < Count ? names[i] : i == Count ? "found" : "lost", event);
            obs_data_release(event);
        }
    }

    void draw()
    {
        std::unique_lock guard(lock, std::try_to_lock);
        auto now = os_gettime_ns();
        auto target = obs_filter_get_target(self), parent = obs_filter_get_parent(self);
        if (!guard || !factory || chosen.name.empty() || !target || !parent || !obs_source_showing(parent) ||
            now < retry || (chosen.end && now >= chosen.end))
            return obs_source_skip_video_filter(self);
        auto tw = obs_source_get_width(target), th = obs_source_get_height(target);
        if (w != tw || h != th) {
            stop();
            w = tw;
            h = th;
        }
        if (!w || !h)
            return obs_source_skip_video_filter(self);
        last = now;
        if (!worker) {
            try {
                worker = std::make_unique<Worker>(factory);
            } catch (...) {
                fail(now);
                return obs_source_skip_video_filter(self);
            }
        }
#ifdef _WIN32
        watch_device();
#endif
        auto &o = chosen.options;
        const bool available = worker->read(result);
        if (result.failed || !capture.poll(*worker, now, o.faces)) {
            fail(now);
            return obs_source_skip_video_filter(self);
        }
        unsigned visible = 0;
        if (result.time && now - result.time <= 300000000) {
            retry = delay = 0;
            for (unsigned i = 0; i < o.faces; ++i)
                if (result.tracks[i].smooth.serial)
                    visible |= 16 | result.tracks[i].smooth.active;
        }
        edges(visible);
        bool sample = available && !capture.staged && now >= capture.next;
        gs_texture_t *image = nullptr;
        if (sample || (visible && o.warp)) {
            image = render(capture.full, w, h, self, nullptr);
            if (!image || (sample && !capture.shrink(image, now, result.hz))) {
                fail(now);
                return obs_source_skip_video_filter(self);
            }
            sprite(image, w, h);
        } else {
            obs_source_skip_video_filter(self);
        }
        if (!visible)
            return;
        if (chosen.picture) {
            if (picture.load(chosen.picture)) {
                for (unsigned i = 0; i < o.faces; ++i)
                    if (result.tracks[i].smooth.serial)
                        picture.draw({result.tracks[i], now, float(w), float(h)}, o, chosen.point);
            }
            return;
        }
        gs_blend_state_push();
        for (bool warp : {true, false}) {
            if (warp && !o.warp)
                continue;
            if (!warp)
                gs_blend_function_separate(GS_BLEND_SRCALPHA, GS_BLEND_INVSRCALPHA, GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
            Batch batch(warp ? image : nullptr);
            for (unsigned i = 0; i < o.faces; ++i) {
                auto &m = result.tracks[i];
                if (m.smooth.serial)
                    for (auto &l : o.layers)
                        if (warp == (l.shape == "warp"))
                            Draw{m, now, float(w), float(h)}.layer(batch, l, o);
            }
        }
        gs_blend_state_pop();
    }
};

struct Request {
    Choice *choice;
    obs_data_t *out;
};

static void control(void *data, calldata_t *params)
{
    auto &f = *static_cast<Filter *>(data);
    auto request = static_cast<Request *>(calldata_ptr(params, "request"));
    if (!request)
        return;
    auto out = request->out;
    std::unique_lock guard(f.lock, std::try_to_lock);
    if (!guard)
        return obs_data_set_string(out, "state", "busy");
    if (request->choice) {
        f.chosen = std::move(*request->choice);
        f.retry = f.delay = 0;
    }
    obs_data_set_string(out, "state", f.retry ? "retrying" : "ready");
    obs_data_set_string(out, "preset", f.chosen.name.c_str());
    obs_data_set_int(out, "workerUs", f.result.costUs);
    obs_data_set_int(out, "rate", f.result.time ? f.result.hz : 0);
}

static void request(obs_data_t *in, obs_data_t *out, void *)
{
    auto op = obs_data_get_string(in, "op");
    const bool set = !strcmp(op, "set"), off = !strcmp(op, "off");
    Choice choice;
    if ((!set && !off && strcmp(op, "status")) || (set && !configure(in, choice)))
        return obs_data_set_string(out, "state", "invalid");
    if (!factory && !off)
        return obs_data_set_string(out, "state", "no_runner");
    auto parent = obs_get_source_by_name(obs_data_get_string(in, "source"));
    if (!parent)
        return obs_data_set_string(out, "state", "no_input");
    auto kind = obs_source_get_unversioned_id(parent);
    if (strcmp(kind, "dshow_input") && strcmp(kind, "v4l2_input") && strcmp(kind, "pipewire-camera-source")) {
        obs_source_release(parent);
        return obs_data_set_string(out, "state", "no_input");
    }
    auto filter = obs_source_get_filter_by_name(parent, title);
    if (!filter && set) {
        filter = obs_source_create_private(id, title, nullptr);
        if (filter)
            obs_source_filter_add(parent, filter);
    }
    if (!filter) {
        obs_data_set_string(out, "state", set ? "failed" : "ready");
    } else if (strcmp(obs_source_get_id(filter), id)) {
        obs_data_set_string(out, "state", "conflict");
    } else if (off) {
        obs_source_filter_remove(parent, filter);
        obs_data_set_string(out, "state", "ready");
    } else {
        calldata_t params{};
        Request call{set ? &choice : nullptr, out};
        calldata_set_ptr(&params, "request", &call);
        if (!proc_handler_call(obs_source_get_proc_handler(filter), "face_control", &params))
            obs_data_set_string(out, "state", "failed");
        calldata_free(&params);
    }
    obs_source_release(filter);
    obs_source_release(parent);
}
} // namespace face

const char *obs_module_name()
{
    return face::title;
}
bool obs_module_load()
{
    obs_source_info info{};
    info.id = face::id;
    info.type = OBS_SOURCE_TYPE_FILTER;
    info.output_flags = OBS_SOURCE_VIDEO;
    info.get_name = [](void *) -> const char * { return face::title; };
    info.create = [](obs_data_t *, obs_source_t *s) -> void * {
        auto f = new face::Filter(s);
        proc_handler_add(obs_source_get_proc_handler(s), "void face_control(ptr request)", face::control, f);
        return f;
    };
    info.video_tick = [](void *data, float) { static_cast<face::Filter *>(data)->tick(); };
    info.video_render = [](void *data, gs_effect_t *) { static_cast<face::Filter *>(data)->draw(); };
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
void obs_module_post_load()
{
    face::vendor = obs_websocket_register_vendor("streamerz-face");
    if (!face::vendor || !obs_websocket_vendor_register_request(face::vendor, "filter", face::request, nullptr))
        blog(LOG_WARNING, "Streamerz face filters could not register with obs-websocket");
}
