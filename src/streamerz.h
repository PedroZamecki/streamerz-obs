// SPDX-License-Identifier: GPL-2.0-or-later
// The Streamerz module for OBS: requests on OBS's own WebSocket server (vendor "streamerz"). It opens
// no port and runs nothing until Streamerz asks.
#pragma once
#include <obs-module.h>

namespace streamerz {
// What this build answers, so Streamerz can ask before it relies on a request.
constexpr int VERSION = 5;

void output_events(void *vendor);
void outputs(obs_data_t *, obs_data_t *out, void *);
void outputs_stop();

// One source profiling sample (profiler.cpp).
void profile_begin(obs_data_t *in, obs_data_t *out, void *);
void profile_read(obs_data_t *in, obs_data_t *out, void *);
void profile_stop();

// Aitum Vertical's own scene links (links.cpp).
void scene_links(obs_data_t *in, obs_data_t *out, void *);
void scene_link(obs_data_t *in, obs_data_t *out, void *);

// A scene's picture in shared memory (view.cpp).
void view_open(obs_data_t *in, obs_data_t *out, void *);
void view_close(obs_data_t *in, obs_data_t *out, void *);
void view_stop();

// Sound levels in shared memory (levels.cpp).
void levels_open(obs_data_t *in, obs_data_t *out, void *);
void levels_stop();

// OBS's own window: Aitum's lists and the transitions (window.cpp).
void aitum_refresh(obs_data_t *in, obs_data_t *out, void *);
void transitions(obs_data_t *in, obs_data_t *out, void *);
void transition_set(obs_data_t *in, obs_data_t *out, void *);
void transition_remove(obs_data_t *in, obs_data_t *out, void *);

// The transitions of Aitum Vertical's canvas (vertical.cpp).
void vertical_transitions(obs_data_t *in, obs_data_t *out, void *);
void vertical_transition_set(obs_data_t *in, obs_data_t *out, void *);
void vertical_transition_remove(obs_data_t *in, obs_data_t *out, void *);
void vertical_transition_scene(obs_data_t *in, obs_data_t *out, void *);

// A source that plays what never reacts in an overlay (film.cpp).
void film_register();
void film_stop();
} // namespace streamerz
