// SPDX-License-Identifier: GPL-2.0-or-later
// A service output belongs to OBS or its plugin. Never retain it between reads.
#include "streamerz.h"
#include <obs-websocket-api.h>
#include <vector>

namespace {
struct Change {
    const char *signal;
    const char *event;
    obs_websocket_vendor vendor;
};

Change changes[] = {
    {"start", "output_started", nullptr},
    {"stop", "output_stopped", nullptr},
    {"reconnect", "output_reconnecting", nullptr},
    {"reconnect_success", "output_reconnected", nullptr},
};

void changed(void *param, calldata_t *data)
{
    auto *change = static_cast<Change *>(param);
    auto *output = static_cast<obs_output_t *>(calldata_ptr(data, "output"));
    if (!output)
        return;
    auto *event = obs_data_create();
    obs_data_set_string(event, "name", obs_output_get_name(output));
    obs_websocket_vendor_emit_event(change->vendor, change->event, event);
    obs_data_release(event);
}

// Do not take a signal lock under the output list lock. A plugin may release
// an output in its stop callback. Take a reference just for the visit.
std::vector<obs_output_t *> services()
{
    std::vector<obs_output_t *> found;
    obs_enum_outputs([](void *data, obs_output_t *output) {
        if (obs_output_get_flags(output) & OBS_OUTPUT_SERVICE)
            if (auto *ref = obs_output_get_ref(output))
                static_cast<std::vector<obs_output_t *> *>(data)->push_back(ref);
        return true;
    }, &found);
    return found;
}
} // namespace

void streamerz::output_events(void *vendor)
{
    for (auto &change : changes)
        change.vendor = vendor;
}

void streamerz::outputs(obs_data_t *, obs_data_t *out, void *)
{
    auto *rows = obs_data_array_create();
    for (auto *output : services()) {
        auto *signals = obs_output_get_signal_handler(output);
        // libobs deduplicates identical (signal, callback, data) subscriptions.
        for (auto &change : changes)
            signal_handler_connect(signals, change.signal, changed, &change);
        auto *row = obs_data_create();
        obs_data_set_string(row, "outputName", obs_output_get_name(output));
        obs_data_set_bool(row, "outputActive", obs_output_active(output));
        obs_data_set_bool(row, "outputReconnecting", obs_output_reconnecting(output));
        obs_data_array_push_back(rows, row);
        obs_data_release(row);
        obs_output_release(output);
    }
    obs_data_set_array(out, "outputs", rows);
    obs_data_array_release(rows);
    obs_data_set_string(out, "state", "ready");
}

void streamerz::outputs_stop()
{
    for (auto *output : services()) {
        auto *signals = obs_output_get_signal_handler(output);
        for (auto &change : changes)
            signal_handler_disconnect(signals, change.signal, changed, &change);
        obs_output_release(output);
    }
}
