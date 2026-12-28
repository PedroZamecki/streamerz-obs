// SPDX-License-Identifier: GPL-2.0-or-later
// A disposable OBS config directory, with the real renderer and the drawn source.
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
    check(saved.items.size() == 3 && saved.broken == std::vector<std::string>{"obs_broken"}, "a broken entry leaves the others alone");
    check(saved.error.find("missing file name.txt") != std::string::npos, "says which file is missing");
    face::remove_design("obs_broken");
    check(face::imported().error.empty(), "a broken entry can be removed");
    // What a crash left in the middle of an import goes with the next one. One being written now stays.
    check(QDir().mkpath(temp.filePath("Câmera/.import-old")) && QDir().mkpath(temp.filePath("Câmera/.import-new")), "leftovers");
    std::filesystem::last_write_time(face::asset_path(temp.filePath("Câmera/.import-old").toStdString()),
                                     std::filesystem::file_time_type::clock::now() - std::chrono::hours(2));
    auto accents = face::save_design(QString::fromUtf8("Óculos do João!"), R"({"tone":{"gray":1}})", {}, {}, {});
    check(accents.key == "obs_oculos_do_joao", "accents leave their letters in the id");
    check(!QFileInfo::exists(temp.filePath("Câmera/.import-old")) && QFileInfo::exists(temp.filePath("Câmera/.import-new")), "old leftovers go");
    face::remove_design(accents.key);
    obs_module_set_locale("pt-BR");
    check(face::explained("line 2: a comma is missing") == QString::fromUtf8("linha 2: falta uma vírgula"), "reasons in Portuguese");
    check(face::explained("obs_a: missing file design.json") == QString::fromUtf8("obs_a: falta o arquivo design.json"), "with a name in them");
    obs_module_set_locale("en-US");
    scripted();
    open();
    check(says(put("cat"), "ready"), "target for the dock");
    // Without audio libobs doesn't wait for its queue: the filter knows when its own work is done.
    auto settled = [] {
        for (int i = 0; i < 5000; ++i) {
            {
                std::lock_guard guard(filter()->lock);
                if (!filter()->pending)
                    return;
            }
            os_sleep_ms(1);
        }
        check(false, "the queue ends");
    };
    auto perform = [&](const char *command) {
        face::change(*filter(), command);
        settled();
        return ask(R"({"op":"status"})");
    };
    auto active = perform("wear.obs_gold");
    check(says(active, "cat") && says(active, "obs_gold"), "several looks");
    check(!says(perform("remove.obs_gold"), "obs_gold"), "toggle one off");
    for (auto command : {"wear.dog", "wear.crown", "remove.dog"})
        face::change(*filter(), command);
    settled();
    active = ask(R"({"op":"status"})");
    check(says(active, "crown") && !says(active, "dog"), "quick clicks are all heard, in order");
    perform("remove.crown");
    check(says(perform("play.obs_cake"), "obs_cake"), "play imported effect");
    check(says(perform("clear"), "obs_cake"), "clearing looks keeps the effect");
    check(!says(perform("stop"), "obs_cake"), "stop the effect");
    check(says(perform("previous"), "obs_gold"), "hotkeys include imported looks");
    check(says(perform("next"), "cat"), "wrap around");
    check(says(ask(R"({"op":"next","group":"animals"})"), "ready"), "protocol can step through the gallery");
    // The shortcuts are the camera's, also for a filter OBS loaded or a request added.
    auto shortcuts = [] {
        int count = 0;
        obs_enum_hotkeys([](void *data, obs_hotkey_id, obs_hotkey_t *key) {
            *static_cast<int *>(data) += !strncmp(obs_hotkey_get_name(key), "streamerz.face.", 15);
            return true;
        }, &count);
        return count;
    };
    check(shortcuts() == int(5 + std::size(face::effects)), "each shortcut once");
    {
        auto parent = obs_filter_get_parent(filter()->self);
        std::unique_ptr<obs_source_t, decltype(&obs_source_release)> self(obs_source_get_ref(filter()->self), obs_source_release);
        obs_source_filter_remove(parent, self.get());
        check(!shortcuts(), "gone with the filter");
        obs_source_filter_add(parent, self.get());
        check(shortcuts() == int(5 + std::size(face::effects)), "back with it");
    }
    face::remove_design("obs_cake");
    check(!says(ask(R"({"op":"looks"})"), "obs_cake"), "removed");
    check(says(ask(R"({"op":"check","layers":[{"effect":"obs_cake"}]})"), "invalid"), "no longer playable");
}
