// SPDX-License-Identifier: GPL-2.0-or-later
// What Streamerz asks of the filters (docs/PROTOCOL.md): each word is read and checked whole before anything changes.
#pragma once

namespace face
{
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
    std::string effect = obs_data_get_string(in, "effect");
    const bool own = personal(effect) || personal(look);
    if (own && (!effect.empty() + !look.empty() + !path.empty() + !art.empty() != 1)) {
        why = "choose just one gallery item";
        return false;
    }
    if (!effect.empty() && !own) {
        if (!art.empty() || !path.empty()) {
            why = "choose either an effect or a design";
            return false;
        }
        for (auto &entry : effects)
            if (effect == entry.id)
                art = entry.text;
        if (art.empty()) {
            why = "unknown effect";
            return false;
        }
    }
    const int inputs = !look.empty() + !art.empty() + personal(effect) + !picture.empty() + !file.empty() + !model.empty() + !path.empty();
    if (inputs != 1 || layer.key.size() > 64 || art.size() > 65536) {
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
        // Not while an update or a removal moves its folder.
        std::unique_lock<std::mutex> reading(gallery_lock, std::defer_lock);
        if (own) {
            reading.lock();
            auto &key = look.empty() ? effect : look;
            path = (folder_for(key) + "/design.json").toStdString();
        } else if (!look.empty()) {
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
        auto chosen = std::make_shared<Look>(path.empty() ? design(Json::parse(art), {}, values, layer.options.dye)
                                                         : design_file(path, values, layer.options.dye));
        if (own) {
            if ((chosen->duration > 0) != !effect.empty())
                throw std::runtime_error("use look for a lasting design and effect for a timed one");
            chosen->id = look.empty() ? effect : look;
        }
        layer.look = std::move(chosen);
        if (layer.look->duration) {
            long long speed;
            if (!number(in, "speed", 100, 25, 400, speed))
                throw std::runtime_error("speed must be 25 to 400 percent");
            layer.speed = float(speed) / 100;
            layer.started = clock_ns();
            layer.elapsed = layer.look->impact + .06f;
            layer.end = layer.started + uint64_t(1e9 * layer.look->duration / layer.speed);
            layer.key = "streamerz:effect";
        } else if (layer.key == "streamerz:effect") {
            throw std::runtime_error("reserved effect key");
        }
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
    bool replace_group = false, restore = false, sync = false, created = false, gone = false;
    std::vector<Layer> layers;
    int faces = 0, events = -1, quality = -1, repair = -1, sway = -1;
    long long maxMs = -1, smoothing = -1;
    obs_data_t *out;
};

// The part of what is on that the scene collection keeps: not the timed layers, not who is listening.
static std::string lasting(const Wanted &w)
{
    std::string text;
    for (auto &l : w.layers)
        if (!l.end)
            text += l.asked + '\n';
    for (unsigned value : {w.faces, unsigned(w.quality), w.maxMs, w.smoothing, unsigned(w.sway), unsigned(w.repair)})
        text += std::to_string(value) + ' ';
    return text;
}

static void control(void *data, calldata_t *params)
{
    auto &f = *static_cast<Filter *>(data);
    auto request = static_cast<Request *>(calldata_ptr(params, "request"));
    if (!request)
        return;
    // Declared before the lock, so it runs after it: what lasts goes to disk at once, not only when OBS closes.
    struct Save {
        bool due = false;
        ~Save()
        {
            if (due)
                obs_frontend_save();
        }
    } save;
    std::lock_guard guard(f.lock);
    if ((request->gone = f.leaving))
        return;
    if (request->restore && !f.restoring)
        return;
    auto &all = f.wanted.layers;
    auto now = clock_ns();
    all.erase(std::remove_if(all.begin(), all.end(), [&](auto &l) { return l.end && now >= l.end; }), all.end());
    auto next = request->op == "set" ? request->layers : all;
    if (request->op == "next")
        next.erase(std::remove_if(next.begin(), next.end(), [](auto &l) { return !l.end; }), next.end());
    if (request->op == "add" || request->op == "next")
        for (auto &l : request->layers) {
            if (request->replace_group && !l.end && !l.look->group.empty())
                next.erase(std::remove_if(next.begin(), next.end(), [&](auto &n) {
                    return !n.end && n.look->group == l.look->group;
                }), next.end());
            auto old = std::find_if(next.begin(), next.end(), [&](auto &n) { return n.key == l.key; });
            if (old == next.end())
                next.push_back(l);
            else
                *old = l;
        }
    if (request->op == "clear")
        next.erase(std::remove_if(next.begin(), next.end(), [](auto &l) { return !l.started; }), next.end());
    if (request->op == "stop")
        next.erase(std::remove_if(next.begin(), next.end(), [](auto &l) { return l.started; }), next.end());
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
        const auto kept = lasting(f.wanted);
        f.transient = false;
        f.restoring = false;
        f.error.clear();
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
        refresh_gallery();
        save.due = !request->restore && lasting(f.wanted) != kept;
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
    obs_data_set_int(request->out, "maxFaces", f.wanted.faces);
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
    auto shots = obs_data_array_create();
    for (auto &effect : effects) {
        auto item = obs_data_create();
        obs_data_set_string(item, "id", effect.id);
        if (std::string(obs_data_get_string(in, "effect")) == effect.id)
            obs_data_set_string(item, "art", effect.text);
        obs_data_array_push_back(shots, item);
        obs_data_release(item);
    }
    auto saved = imported();
    for (auto &entry : saved.items) {
        if (!entry.effect && !only.empty() && only != entry.key)
            continue;
        auto item = obs_data_create();
        obs_data_set_string(item, "id", entry.key.c_str());
        obs_data_set_string(item, "name", entry.name.c_str());
        obs_data_set_string(item, "group", entry.group.c_str());
        obs_data_set_string(item, "preview", (folder_for(entry.key) + "/preview.png").toUtf8().constData());
        if (entry.key == (entry.effect ? obs_data_get_string(in, "effect") : only))
            obs_data_set_string(item, "art", entry.text.c_str());
        obs_data_array_push_back(entry.effect ? shots : list, item);
        obs_data_release(item);
    }
    if (!saved.error.empty())
        obs_data_set_string(out, "why", saved.error.c_str());
    obs_data_set_array(out, "effects", shots);
    obs_data_array_release(shots);
    obs_data_set_bool(out, "standalone", true);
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
    call.replace_group = obs_data_get_bool(in, "replaceGroup");
    auto refuse = [&](const char *state, const char *why) {
        obs_data_set_string(out, "state", state);
        if (*why)
            obs_data_set_string(out, "why", why);
    };
    if (call.op == "looks")
        return list_looks(in, out);
    if (call.op == "save_design") {
        try {
            auto entry = save_design(QString::fromUtf8(obs_data_get_string(in, "name")), obs_data_get_string(in, "art"),
                                     obs_data_get_string(in, "design"), obs_data_get_string(in, "model"), obs_data_get_string(in, "on"));
            gallery_changed();
            obs_data_set_string(out, "id", entry.key.c_str());
            obs_data_set_string(out, "kind", entry.effect ? "effect" : "look");
            return refuse("ready", "");
        } catch (const std::exception &error) {
            return refuse("invalid", error.what());
        }
    }
    if (call.op == "play") {
        std::string why;
        if (!read_layer(in, call.layers.emplace_back(), why))
            return refuse("invalid", why.c_str());
        if (!call.layers.front().started)
            return refuse("invalid", "an effect needs effect.duration");
        call.op = "add";
    }
    const bool checking = call.op == "check";
    const bool off = call.op == "off", write = call.op == "set" || call.op == "add" || call.op == "next", preview = call.op == "preview";
    const bool trying = call.op == "try_on";
    const bool watch = call.op == "watch" || call.op == "catch_up";
    if (write && obs_data_has_user_value(in, "micUuid")) {
        call.sync = true;
        call.mic = obs_data_get_string(in, "micUuid");
    }
    if (!watch && !off && !checking && !write && !trying && !preview && call.op != "status" && call.op != "stop" && call.op != "remove")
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
    if ((write && call.layers.empty()) || preview || trying || checking) {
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
    if ((preview || checking) && obs_data_get_bool(in, "requireEffect") &&
        (call.layers.size() != 1 || !call.layers.front().started))
        return refuse("invalid", "an effect needs effect.duration");
    if (checking)
        return refuse("ready", "");
    if (preview) {
        long long turn, tilt;
        if (obs_data_has_user_value(in, "frameMs")) {
            long long frame;
            if (!number(in, "frameMs", 0, 0, 30000, frame))
                return refuse("invalid", "frameMs must be 0 to 30000");
            for (auto &l : call.layers)
                if (l.started)
                    l.elapsed = float(frame) / 1000;
        }
        Preview shot;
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
    if (call.op == "next") {
        std::string group = obs_data_get_string(in, "group");
        std::vector<std::string> names;
        for (auto &[name, text] : gallery())
            if (group.empty() || Json::parse(text)["group"].text == group)
                names.push_back(name);
        for (auto &entry : imported().items)
            if (!entry.effect && (group.empty() || entry.group == group))
                names.push_back(entry.key);
        if (names.empty())
            return refuse("invalid", "unknown look group");
        auto query = obs_data_create(), answer = obs_data_create();
        obs_data_set_string(query, "source", obs_data_get_string(in, "source"));
        obs_data_set_string(query, "op", "status");
        request(query, answer, nullptr);
        obs_data_release(query);
        auto layers = obs_data_get_array(answer, "layers");
        size_t index = 0;
        for (size_t i = 0; i < obs_data_array_count(layers); ++i) {
            auto layer = obs_data_array_item(layers, i);
            auto it = std::find(names.begin(), names.end(), obs_data_get_string(layer, "look"));
            if (it != names.end() && !obs_data_get_int(layer, "left"))
                index = (it - names.begin() + 1) % names.size();
            obs_data_release(layer);
        }
        obs_data_array_release(layers);
        obs_data_release(answer);
        auto pick = obs_data_create();
        obs_data_set_string(pick, "look", names[index].c_str());
        call.layers.clear();
        std::string why;
        bool ok = read_layer(pick, call.layers.emplace_back(), why);
        obs_data_release(pick);
        if (!ok)
            return refuse("invalid", why.c_str());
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
        // A person may have renamed the filter in OBS.
        if (!filter)
            obs_source_enum_filters(parent, [](obs_source_t *, obs_source_t *child, void *context) {
                auto &found = *static_cast<obs_source_t **>(context);
                if (!found && !strcmp(obs_source_get_id(child), id))
                    found = obs_source_get_ref(child);
            }, &filter);
        call.created = call.gone = false;
        if (filter && strcmp(obs_source_get_id(filter), id)) {
            refuse("conflict", "another filter has this name");
        } else if (off) {
            if (filter) {
                take_off(parent, filter);
                obs_frontend_save();
            }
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
