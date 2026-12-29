// SPDX-License-Identifier: GPL-2.0-or-later
#include "outputs.cpp"
#include "isolated.h"
#include <cstring>

static obs_output_t *make(const char *id, uint32_t flags)
{
    obs_output_info info{};
    info.id = id;
    info.flags = flags;
    info.get_name = [](void *) { return "Test"; };
    info.create = [](obs_data_t *, obs_output_t *output) -> void * { return output; };
    info.destroy = [](void *) {};
    info.start = [](void *) { return false; };
    info.stop = [](void *, uint64_t) {};
    info.protocols = "TEST";
    obs_register_output(&info);
    return obs_output_create(id, id, nullptr, nullptr);
}

int main()
{
    const Isolated obs(30);
    auto *file = make("file", 0);
    auto *stream = make("live", OBS_OUTPUT_SERVICE);
    check(file && stream, "test outputs");
    for (int i = 0; i < 2; ++i) {
        auto *out = obs_data_create();
        streamerz::outputs(nullptr, out, nullptr);
        auto *rows = obs_data_get_array(out, "outputs");
        check(obs_data_array_count(rows) == 1, "services only");
        auto *row = obs_data_array_item(rows, 0);
        check(!strcmp(obs_data_get_string(row, "outputName"), "live"), "runtime name");
        check(obs_data_has_user_value(row, "outputActive") && !obs_data_get_bool(row, "outputActive"), "inactive");
        check(obs_data_has_user_value(row, "outputReconnecting"), "reconnect state");
        obs_data_release(row);
        obs_data_array_release(rows);
        obs_data_release(out);
    }
    obs_output_release(stream);
    check(services().empty(), "subscriptions do not keep outputs alive");
    streamerz::outputs_stop();
    obs_output_release(file);
}
