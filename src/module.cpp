// SPDX-License-Identifier: GPL-2.0-or-later
#include "streamerz.h"
#include <obs-websocket-api.h>

OBS_DECLARE_MODULE()

namespace {
void version(obs_data_t *, obs_data_t *out, void *)
{
    obs_data_set_int(out, "version", streamerz::VERSION);
    obs_data_set_string(out, "build", STREAMERZ_BUILD);
    obs_data_set_string(out, "release", STREAMERZ_RELEASE);
    obs_data_set_bool(out, "profiling", true);
    obs_data_set_bool(out, "view", true);
    // What a view can share is only known when one opens: this says the request has the field.
    obs_data_set_bool(out, "textures", true);
    obs_data_set_bool(out, "transitions", true);
    obs_data_set_bool(out, "levels", true);
    obs_data_set_bool(out, "films", true);
#if LIBOBS_API_MAJOR_VER >= 31
    obs_data_set_bool(out, "links", true);
    obs_data_set_bool(out, "adopt", true);
    obs_data_set_bool(out, "verticalTransitions", true);
#else
    obs_data_set_bool(out, "links", false);
#endif
}
} // namespace

const char *obs_module_name()
{
    return "Streamerz";
}

bool obs_module_load()
{
    streamerz::film_register();
    return true;
}

void obs_module_post_load()
{
    auto vendor = obs_websocket_register_vendor("streamerz");
    if (!vendor) {
        blog(LOG_WARNING, "Streamerz %s (%s) could not register its vendor with obs-websocket",
             STREAMERZ_RELEASE, STREAMERZ_BUILD);
        return;
    }
    streamerz::output_events(vendor);
    const struct {
        const char *name;
        obs_websocket_request_callback_function answer;
        void *param;
    } requests[] = {
        {"version", version, nullptr},
        {"outputs", streamerz::outputs, nullptr},
        {"profile_begin", streamerz::profile_begin, nullptr},
        {"profile_read", streamerz::profile_read, nullptr},
        {"scene_links", streamerz::scene_links, nullptr},
        {"scene_adopt", streamerz::scene_link, vendor},
        {"scene_link", streamerz::scene_link, nullptr},
        {"view_open", streamerz::view_open, nullptr},
        {"view_close", streamerz::view_close, nullptr},
        {"levels_open", streamerz::levels_open, nullptr},
        {"aitum_refresh", streamerz::aitum_refresh, nullptr},
        {"transitions", streamerz::transitions, nullptr},
        {"transition_set", streamerz::transition_set, nullptr},
        {"transition_remove", streamerz::transition_remove, nullptr},
        {"vertical_transitions", streamerz::vertical_transitions, nullptr},
        {"vertical_transition_set", streamerz::vertical_transition_set, nullptr},
        {"vertical_transition_remove", streamerz::vertical_transition_remove, nullptr},
        {"vertical_transition_scene", streamerz::vertical_transition_scene, nullptr},
    };
    for (const auto &r : requests) {
        if (!obs_websocket_vendor_register_request(vendor, r.name, r.answer, r.param)) {
            blog(LOG_WARNING, "Streamerz %s (%s) stopped registering requests at %s",
                 STREAMERZ_RELEASE, STREAMERZ_BUILD, r.name);
            return;
        }
    }
    blog(LOG_INFO, "Streamerz %s (%s) registered with obs-websocket, protocol %d",
         STREAMERZ_RELEASE, STREAMERZ_BUILD, streamerz::VERSION);
}

void obs_module_unload()
{
    streamerz::outputs_stop();
    streamerz::profile_stop();
    streamerz::view_stop();
    streamerz::levels_stop();
    streamerz::film_stop();
}
