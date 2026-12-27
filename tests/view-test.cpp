// SPDX-License-Identifier: GPL-2.0-or-later
// Isolated Linux test of a scene's picture in shared memory, with a second canvas as Aitum Vertical makes one.
#include "view.cpp"
#include "share.cpp"
#include "isolated.h"

static View *open_view(obs_source_t *scene)
{
    obs_data_t *in = obs_data_create(), *out = obs_data_create();
    obs_data_set_string(in, "sceneUuid", obs_source_get_uuid(scene));
    obs_data_set_int(in, "maxEdge", 160);
    streamerz::view_open(in, out, nullptr);
    check(!strcmp(obs_data_get_string(out, "state"), "ready"), "the view opens");
    check(obs_data_get_int(out, "width") == 160 && obs_data_get_int(out, "height") == 90, "at the size asked");
    obs_data_release(in);
    obs_data_release(out);
    return views.back().get();
}

// Asked before the view's own work, in each of OBS's calls.
static struct Watch {
    Header *header;
    uint64_t frame = 0, seq = 0;
    uint32_t calls = 0, frames = 0, early = 0;
} watch;

static void look(void *)
{
    const uint64_t frame = obs_get_video_frame_time(), seq = watch.header->seq;
    watch.calls++;
    if (frame != watch.frame) {
        watch.frames++;
        // Copied by a later call of the frame before, the one it was drawn in.
        watch.early += seq != watch.seq;
    }
    watch.frame = frame;
    // The first call copies: what the next ones see is the same.
    watch.seq = seq;
}

int main()
{
    const Isolated obs(30);
    obs_source_info type{};
    type.type = OBS_SOURCE_TYPE_INPUT;
    type.id = "fixture";
    type.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
    type.get_name = [](void *) { return "Fixture"; };
    type.create = [](obs_data_t *, obs_source_t *s) -> void * { return s; };
    type.destroy = [](void *) {};
    type.get_width = [](void *) { return 320u; };
    type.get_height = [](void *) { return 180u; };
    type.video_render = [](void *, gs_effect_t *) {
        gs_effect_t *solid = obs_get_base_effect(OBS_EFFECT_SOLID);
        vec4 red;
        vec4_set(&red, 1, 0, 0, 1);
        gs_effect_set_vec4(gs_effect_get_param_by_name(solid, "color"), &red);
        while (gs_effect_loop(solid, "Solid"))
            gs_draw_sprite(nullptr, 0, 320, 180);
    };
    obs_register_source(&type);
    obs_source_t *source = obs_source_create("fixture", "Red", nullptr, nullptr);
    obs_scene_t *scene = obs_scene_create("Scene");
    obs_scene_add(scene, source);
    obs_set_output_source(0, obs_scene_get_source(scene));
    obs_canvas_t *vertical = obs.vertical();

    View *view = open_view(obs_scene_get_source(scene));
    watch.header = &view->header();
    obs_add_main_rendered_callback(look, nullptr);
    for (int i = 0; i < 500; i++) {
        watch.header->want++;
        os_sleep_ms(4);
    }
    os_sleep_ms(200);
    obs_remove_main_rendered_callback(look, nullptr);
    const uint64_t seq = watch.header->seq;
    check(watch.calls > watch.frames * 3 / 2, "OBS calls once for each canvas");
    check(seq > watch.frames / 2, "pictures follow OBS's frames");
    check(!watch.early, "a picture is never read in the frame it was drawn in");
    const uint8_t *pixel = view->memory->data + PIXELS + (seq % 2) * 160 * 4 * 90 + (45 * 160 + 80) * 4;
    check(pixel[0] < 3 && pixel[1] < 3 && pixel[2] > 252, "the scene's colours");
    os_sleep_ms(200);
    check(watch.header->seq == seq, "nothing is drawn unless it is asked for");

    obs_data_t *in = obs_data_create(), *out = obs_data_create();
    obs_data_set_string(in, "name", view->memory->name.c_str());
    streamerz::view_close(in, out, nullptr);
    os_sleep_ms(200);
    check(!open_views, "a closed view goes");
    streamerz::view_close(in, out, nullptr);
    check(!strcmp(obs_data_get_string(out, "state"), "expired"), "once");
    obs_data_release(in);
    obs_data_release(out);

    streamerz::view_stop();
    obs_set_output_source(0, nullptr);
    obs_source_release(source);
    obs_source_remove(obs_scene_get_source(scene));
    obs_scene_release(scene);
    obs_canvas_remove(vertical);
    obs_canvas_release(vertical);
    puts("view: ok");
}
