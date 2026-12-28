// SPDX-License-Identifier: GPL-2.0-or-later
// A disposable OBS config directory, with the real renderer and no source.
#pragma once
static void test_library()
{
    QTemporaryDir temp;
    check(temp.isValid(), "scratch directory");
    face::test_folder = temp.filePath("Câmera");
    auto save = [&](const char *name, const char *file, bool model = false) {
        auto in = obs_data_create(), out = obs_data_create();
        obs_data_set_string(in, "op", "save_design");
        obs_data_set_string(in, "name", name);
        obs_data_set_string(in, model ? "model" : "design", face::asset_name(std::filesystem::absolute(file)).c_str());
        face::request(in, out, nullptr);
        std::string answer = obs_data_get_json(out);
        obs_data_release(in);
        obs_data_release(out);
        return answer;
    };
    check(says(save("Gold", "face/looks/brass.glb", true), "obs_gold"), "import a GLB");
    check(says(save("Cat", "face/looks/lynx.json"), "obs_cat"), "import an image");
    check(says(save("Cake", "face/effects/pie.json"), "obs_cake"), "import an effect");
    check(says(save("Cake", "face/looks/cat.json"), "invalid"), "no overwrite");
    check(says(save("Bad", "face/looks/lynx.png"), "invalid"), "reject bad JSON");
    check(says(save("Bad", "face/looks/cat.json", true), "invalid"), "reject bad GLB");
    check(says(ask(R"({"op":"save_design","name":"Bad","art":"{\"image\":\"../bad.png\"}"})"), "invalid"), "no traversal");
    check(says(ask(R"({"op":"looks","look":"obs_cat"})"), "lynx.png"), "return the design");
    check(says(ask(R"({"op":"looks","effect":"obs_cake"})"), "duration"), "return the effect");
    check(says(ask(R"({"op":"check","layers":[{"look":"obs_gold"},{"look":"obs_cat"},{"effect":"obs_cake"}]})"), "ready"), "use copies by id");
    check(says(ask(R"({"op":"check","layers":[{"look":"obs_cake"}]})"), "invalid"), "wrong kind");
    check(face::imported(true).items.size() == 3, "three thumbnails");
    check(QDir().mkpath(temp.filePath("Câmera/obs_broken")), "simulate a partial import");
    auto saved = face::imported(true);
    check(saved.items.size() == 3 && !saved.error.empty(), "a broken entry leaves the others alone");
    face::remove_design("obs_cake");
    check(!says(ask(R"({"op":"looks"})"), "obs_cake"), "removed");
    check(says(ask(R"({"op":"check","layers":[{"effect":"obs_cake"}]})"), "invalid"), "no longer playable");
}
