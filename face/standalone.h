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
// and render callbacks. Keep a single pending job per filter.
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
    call.op = cmd == "restore" || cmd == "clear" ? "set" : cmd;
    std::string why;
    if (cmd == "restore") {
        auto list = obs_data_get_array(in, "layers");
        if (obs_data_array_count(list) > most_layers)
            why = "too many looks at once";
        for (size_t i = 0; why.empty() && i < obs_data_array_count(list); ++i) {
            auto layer = obs_data_array_item(list, i);
            read_layer(layer, call.layers.emplace_back(), why);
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
    } else if (cmd == "remove") {
        call.key = obs_data_get_string(in, "removeKey");
    } else if (cmd.rfind("play.", 0) == 0 || cmd == "play") {
        auto layer = obs_data_create();
        if (cmd == "play")
            obs_data_set_string(layer, "design", obs_data_get_string(in, "effectFile"));
        else
            obs_data_set_string(layer, "effect", cmd.c_str() + 5);
        call.op = "add";
        if (read_layer(layer, call.layers.emplace_back(), why) && !call.layers.front().started)
            why = "Choose a JSON file with effect.duration";
        obs_data_release(layer);
    } else if (cmd != "clear" && cmd != "stop") {
        auto layer = obs_data_create();
        auto &all = gallery();
        std::string name = obs_data_get_string(in, "pick");
        if (cmd == "next" || cmd == "previous") {
            std::lock_guard guard(f.lock);
            auto &layers = f.wanted.layers;
            auto it = std::find_if(all.begin(), all.end(), [&](auto &v) {
                return !layers.empty() && v.first == layers.front().look->id;
            });
            auto index = it == all.end() ? (cmd == "next" ? 0 : all.size()-1)
                : (it - all.begin() + (cmd == "next" ? 1 : all.size()-1)) % all.size();
            name = all[index].first;
            call.op = "set";
        }
        obs_data_set_string(layer, "look", name.empty() ? all.front().first.c_str() : name.c_str());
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
    {
        std::lock_guard guard(f.lock);
        f.restoring = f.pending = false;
        f.error = why;
    }
    if (!why.empty())
        blog(LOG_WARNING, "Streamerz face filters: %s", why.c_str());
    obs_source_update_properties(job->source);
}

static void change(Filter &f, const char *command, obs_data_t *saved = nullptr)
{
    {
        std::lock_guard guard(f.lock);
        if (f.pending || f.leaving)
            return;
        f.pending = true;
        f.restoring = saved != nullptr;
    }
    auto settings = obs_data_create();
    auto current = obs_source_get_settings(f.self);
    obs_data_apply(settings, saved ? saved : current);
    obs_data_release(current);
    auto job = new Change{obs_source_get_ref(f.self), &f, settings, command};
    obs_queue_task(OBS_TASK_DESTROY, apply_change, job, false);
}

static void shortcuts(Filter &f)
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
    auto bind = [&](const char *name, const char *label) {
        obs_hotkey_register_source(f.self, (std::string("streamerz.face.") + name).c_str(), label, key, &f);
    };
    bind("toggle", "Streamerz: toggle face filters");
    bind("next", "Streamerz: next look");
    bind("previous", "Streamerz: previous look");
    for (auto &entry : effects)
        bind((std::string("play.") + entry.id).c_str(), (std::string("Streamerz: play ") + entry.id).c_str());
    bind("play", "Streamerz: play custom effect");
    bind("stop", "Streamerz: stop effect");
}

static obs_properties_t *properties(void *data)
{
    auto props = obs_properties_create();
    auto &all = gallery();
    auto list = [&](const char *key, const char *label) {
        return obs_properties_add_list(props, key, label, OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
    };
    auto pick = list("pick", "Look");
    for (auto &entry : all)
        obs_property_list_add_string(pick, entry.first.c_str(), entry.first.c_str());
    auto button = [&](const char *name, const char *label) {
        obs_properties_add_button2(props, name, label, [](obs_properties_t *, obs_property_t *p, void *context) {
            if (context)
                change(*static_cast<Filter *>(context), obs_property_name(p));
            return false;
        }, data);
    };
    button("set", "Wear only this look");
    button("add", "Add layer");
    auto remove = list("removeKey", "Layers");
    if (data) {
        auto &f = *static_cast<Filter *>(data);
        std::lock_guard guard(f.lock);
        for (auto &l : f.wanted.layers)
            if (!l.end)
                obs_property_list_add_string(remove, l.key.c_str(), l.key.c_str());
        if (!f.error.empty())
            obs_properties_add_text(props, "error", f.error.c_str(), OBS_TEXT_INFO);
    }
    button("remove", "Remove selected layer");
    button("clear", "Clear all layers");
    for (auto &entry : effects)
        button((std::string("play.") + entry.id).c_str(), (std::string("Play ") + entry.id).c_str());
    obs_properties_add_path(props, "effectFile", "Custom effect", OBS_PATH_FILE, "Effect (*.json)", nullptr);
    button("play", "Play custom effect");
    button("stop", "Stop effect");
    return props;
}
} // namespace face
