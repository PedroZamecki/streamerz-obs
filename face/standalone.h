// SPDX-License-Identifier: GPL-2.0-or-later
// OBS owns the scene collection and the shortcuts. No websocket client is required.
#pragma once

namespace face
{
static void save_filter(void *data, obs_data_t *settings)
{
    auto &f = *static_cast<Filter *>(data);
    std::lock_guard guard(f.lock);
    if (f.restoring || !f.error.empty())
        return;
    auto list = obs_data_array_create();
    for (auto &l : f.wanted.layers) {
        if (l.end)
            continue;
        auto layer = obs_data_create_from_json(l.asked.c_str());
        obs_data_array_push_back(list, layer);
        obs_data_release(layer);
    }
    obs_data_set_array(settings, "layers", list);
    obs_data_array_release(list);
    obs_data_set_int(settings, "faces", f.wanted.faces);
    obs_data_set_string(settings, "quality", qualities[unsigned(f.wanted.quality)]);
    obs_data_set_int(settings, "maxDelayMs", f.wanted.maxMs);
    obs_data_set_int(settings, "smoothing", f.wanted.smoothing);
    obs_data_set_bool(settings, "sway", f.wanted.sway);
    obs_data_set_bool(settings, "catchUp", f.wanted.repair);
}

// Geometry and files are prepared on OBS's existing queue, away from the UI
// and render callbacks. A few quick clicks wait their turn.
constexpr unsigned most_waiting = 8;
struct Change {
    obs_source_t *source;
    Filter *filter;
    obs_data_t *settings;
    std::string command;
    ~Change()
    {
        obs_data_release(settings);
        obs_source_release(source);
    }
};

static void apply_change(void *data)
{
    std::unique_ptr<Change> job(static_cast<Change *>(data));
    auto &f = *job->filter;
    auto in = job->settings;
    auto &cmd = job->command;
    auto out = obs_data_create();
    Request call;
    call.out = out;
    call.op = cmd == "restore" ? "set" : cmd;
    std::string why, skipped;
    if (cmd == "restore") {
        auto list = obs_data_get_array(in, "layers");
        if (obs_data_array_count(list) > most_layers)
            why = "too many looks at once";
        for (size_t i = 0; why.empty() && i < obs_data_array_count(list); ++i) {
            auto layer = obs_data_array_item(list, i);
            std::string error;
            if (!read_layer(layer, call.layers.emplace_back(), error)) {
                call.layers.pop_back();
                if (skipped.empty())
                    skipped = error;
            }
            obs_data_release(layer);
        }
        obs_data_array_release(list);
        long long count;
        if (!number(in, "faces", 1, 1, limit, count) || !number(in, "maxDelayMs", 70, 0, 200, call.maxMs) ||
            !number(in, "smoothing", 50, 0, 100, call.smoothing))
            why = "invalid tracking settings";
        call.faces = int(count);
        call.sway = obs_data_get_bool(in, "sway");
        call.repair = obs_data_get_bool(in, "catchUp");
        for (unsigned i = 0; i < std::size(qualities); ++i)
            if (!strcmp(qualities[i], obs_data_get_string(in, "quality")))
                call.quality = int(i);
        call.restore = true;
    } else if (cmd.rfind("remove.", 0) == 0) {
        call.op = "remove";
        call.key = cmd.substr(7);
    } else if (cmd.rfind("play.", 0) == 0 || cmd == "play") {
        auto layer = obs_data_create();
        if (cmd == "play" && *obs_data_get_string(in, "lastEffect"))
            obs_data_set_string(layer, "effect", obs_data_get_string(in, "lastEffect"));
        else if (cmd == "play")
            obs_data_set_string(layer, "design", obs_data_get_string(in, "effectFile"));
        else
            obs_data_set_string(layer, "effect", cmd.c_str() + 5);
        call.op = "add";
        if (read_layer(layer, call.layers.emplace_back(), why) && !call.layers.front().started)
            why = "Choose a JSON file with effect.duration";
        obs_data_release(layer);
    } else if (cmd != "clear" && cmd != "stop") {
        auto layer = obs_data_create();
        std::string name;
        call.op = "add";
        if (cmd == "next" || cmd == "previous") {
            std::vector<std::string> all;
            for (auto &entry : looks)
                all.emplace_back(entry.id);
            for (auto &entry : imported().items)
                if (!entry.effect)
                    all.push_back(entry.key);
            std::lock_guard guard(f.lock);
            auto &layers = f.wanted.layers;
            auto it = layers.empty() ? all.end() : std::find(all.begin(), all.end(), layers.front().look->id);
            auto index = it == all.end() ? (cmd == "next" ? 0 : all.size()-1)
                : (it - all.begin() + (cmd == "next" ? 1 : all.size()-1)) % all.size();
            name = all[index];
            call.op = "next";
        } else {
            name = cmd.substr(5);
        }
        obs_data_set_string(layer, "look", name.c_str());
        read_layer(layer, call.layers.emplace_back(), why);
        obs_data_release(layer);
    }
    if (why.empty()) {
        calldata_t params{};
        calldata_set_ptr(&params, "request", &call);
        control(&f, &params);
        calldata_free(&params);
        why = obs_data_get_string(out, "why");
    }
    obs_data_release(out);
    if (why.empty())
        why = skipped;
    {
        std::lock_guard guard(f.lock);
        if (cmd == "restore")
            f.restoring = false;
        --f.pending;
        f.error = why;
    }
    if (!why.empty())
        blog(LOG_WARNING, "Streamerz face filters: %s", why.c_str());
    obs_source_update_properties(job->source);
    refresh_gallery();
}

static void change(Filter &f, const char *command, obs_data_t *saved = nullptr)
{
    {
        std::lock_guard guard(f.lock);
        if (f.pending >= most_waiting || f.leaving)
            return;
        ++f.pending;
        f.restoring |= saved != nullptr;
    }
    auto settings = obs_data_create();
    auto current = obs_source_get_settings(f.self);
    obs_data_apply(settings, saved ? saved : current);
    obs_data_release(current);
    auto job = new Change{obs_source_get_ref(f.self), &f, settings, command};
    obs_queue_task(OBS_TASK_DESTROY, apply_change, job, false);
}

// The filters that are on a camera, and the imported effects (id and name) each of them has a shortcut for.
// Guarded by keys_lock, which is held for no file and no other lock of ours.
static std::mutex keys_lock;
static std::vector<Filter *> keyed;
static std::map<std::string, std::string> importedShots;

static obs_hotkey_id shortcut(Filter &f, const std::string &name, const QString &label)
{
    auto key = [](void *data, obs_hotkey_id, obs_hotkey_t *hotkey, bool pressed) {
        if (!pressed)
            return;
        auto &filter = *static_cast<Filter *>(data);
        auto command = obs_hotkey_get_name(hotkey) + strlen("streamerz.face.");
        if (!strcmp(command, "toggle"))
            obs_source_set_enabled(filter.self, !obs_source_enabled(filter.self));
        else
            change(filter, command);
    };
    // OBS gives a shortcut the keys it was saved with when it is made.
    return obs_hotkey_register_source(f.keysOn, ("streamerz.face." + name).c_str(), label.toUtf8().constData(), key, &f);
}

static QString play_label(const QString &name)
{
    return label("Play").arg(name);
}

// One shortcut for each imported effect: those that are new are added, those that are gone are taken away, and the
// rest stay as they are, with their keys. `damaged` ones keep theirs until they are removed or imported again.
static void bind_shots(Filter &f, const std::vector<std::string> &damaged)
{
    for (auto it = f.shots.begin(); it != f.shots.end();) {
        if (importedShots.count(it->first) || std::find(damaged.begin(), damaged.end(), it->first) != damaged.end()) {
            ++it;
            continue;
        }
        obs_hotkey_unregister(it->second);
        it = f.shots.erase(it);
    }
    for (auto &[id, name] : importedShots) {
        auto text = play_label(QString::fromStdString(name));
        if (auto found = f.shots.find(id); found != f.shots.end())
            obs_hotkey_set_description(found->second, text.toUtf8().constData());
        else
            f.shots[id] = shortcut(f, "play." + id, text);
    }
}

static void shortcuts_follow(const Library &saved)
{
    std::lock_guard guard(keys_lock);
    importedShots.clear();
    for (auto &entry : saved.items)
        if (entry.effect)
            importedShots[entry.key] = entry.name;
    for (auto f : keyed)
        bind_shots(*f, saved.broken);
}

// On the source, not on the filter: OBS loads filters as private sources, and those get no shortcuts.
// No file is read here, this is OBS's UI thread: the effects are those read before.
static void shortcuts(Filter &f, obs_source_t *parent)
{
    std::lock_guard guard(keys_lock);
    f.keysOn = parent;
    keyed.push_back(&f);
    auto bind = [&](const std::string &name, const QString &text) { f.keys.push_back(shortcut(f, name, text)); };
    bind("toggle", label("Toggle"));
    bind("next", label("Next"));
    bind("previous", label("Previous"));
    for (auto &entry : effects)
        bind(std::string("play.") + entry.id, play_label(label(entry.id)));
    bind_shots(f, {});
    bind("play", label("Custom"));
    bind("stop", label("End"));
}

static void no_shortcuts(Filter &f)
{
    std::lock_guard guard(keys_lock);
    keyed.erase(std::remove(keyed.begin(), keyed.end(), &f), keyed.end());
    for (auto key : std::exchange(f.keys, {}))
        obs_hotkey_unregister(key);
    for (auto &[id, key] : std::exchange(f.shots, {}))
        obs_hotkey_unregister(key);
    f.keysOn = nullptr;
}

static obs_properties_t *properties(void *data)
{
    auto props = obs_properties_create();
    auto button = [&](const char *name, const char *label) {
        obs_properties_add_button2(props, name, obs_module_text(label), [](obs_properties_t *, obs_property_t *p, void *context) {
            if (context) {
                auto &filter = *static_cast<Filter *>(context);
                auto command = obs_property_name(p);
                if (!strcmp(command, "gallery"))
                    open_gallery(filter.self);
                else
                    change(filter, command);
            }
            return false;
        }, data);
    };
    button("gallery", "Open");
    button("clear", "Clear");
    button("stop", "Stop");
    if (data) {
        auto &f = *static_cast<Filter *>(data);
        std::lock_guard guard(f.lock);
        if (!f.error.empty())
            obs_properties_add_text(props, "error", explained(f.error).toUtf8().constData(), OBS_TEXT_INFO);
    }
    return props;
}
} // namespace face
