// SPDX-License-Identifier: GPL-2.0-or-later
// Local file checks and previews in isolated libobs. Only the built-in drawn camera can be opened.
#pragma once
static int author(int argc, char **argv)
{
    if (argc < 3)
        return 2;
    std::string path = face::asset_name(std::filesystem::absolute(face::asset_path(argv[2])));
    unsigned cues = 0;
    try {
        auto look = face::design_file(path);
        auto cue = [&](int trigger) {
            if (trigger >= 0)
                cues |= 1u << trigger;
        };
        cue(look.when);
        for (auto &effect : look.magic)
            cue(effect.when);
        for (auto &bend : look.bends)
            cue(bend.when);
        if (std::string(argv[1]) == "check")
            return std::puts("Ready"), 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "%s: %s\n", argv[2], e.what());
        return 1;
    }
    if (argc < 4)
        return 2;
    unsigned frames = argc > 4 ? unsigned(atoi(argv[4])) : 1;
    check(frames && frames <= 300, "render FILE OUTPUT [1..300 frames]");
    w = h = 800;
    Isolated obs(30);
    scripted();
    open();
    obs_source_inc_showing(camera);
    auto layer = obs_data_create();
    obs_data_set_string(layer, "design", path.c_str());
    std::string request = std::string("{\"op\":\"set\",\"layers\":[") + obs_data_get_json(layer) + "]}";
    obs_data_release(layer);
    check(says(ask(request), "ready"), "read design");
    std::ofstream movie;
    if (frames > 1)
        movie.open(argv[3], std::ios::binary);
    for (unsigned i = 0; i < frames; ++i) {
        fixture::Head head;
        head.studio();
        head.cy = .56f;
        head.scale = 21;
        float t = float(i) / 30;
        head.yaw = .48f * std::sin(2.0943951f * t);
        head.roll = .085f * std::sin(4.18879f * t);
        head.smile = .28f + .23f * std::sin(t * 2);
        head.left = head.right = std::max(0.f, 1 - 12 * std::abs(std::fmod(t, 2.f) - .8f));
        head.open = .34f * std::pow(std::sin(t * 9), 2.f);
        active = (head.smile > .45f ? 1u << face::Smile : 0) | (head.left > .5f ? 1u << face::Blink : 0) |
                 (head.open > .3f ? 1u << face::Mouth : 0);
        // Exercise requested triggers in a still or a short burst in a film.
        if (frames == 1 || std::fmod(t, 3.f) > 1.5f) {
            active = active | cues;
            if (cues & (1u << face::Smile))
                head.smile = .8f;
            if (cues & (1u << face::Mouth))
                head.open = .65f;
            if (cues & (1u << face::Brows))
                head.brows = 1;
            if (cues & (1u << face::Kiss))
                head.kiss = 1;
            if (cues & (1u << face::Blink | 1u << face::WinkLeft))
                head.left = 1;
            if (cues & (1u << face::Blink | 1u << face::WinkRight))
                head.right = 1;
        }
        pose(head);
        run(i ? 1 : 24);
        auto drawn = frame();
        if (frames == 1)
            write(argv[3], drawn, w, h);
        else {
            movie.write(reinterpret_cast<const char *>(drawn.data()), std::streamsize(drawn.size() * 4));
            check(bool(movie), "write movie frames");
        }
    }
    obs_source_dec_showing(camera);
    ask(R"({"op":"off"})");
    close();
    settle();
    return 0;
}
