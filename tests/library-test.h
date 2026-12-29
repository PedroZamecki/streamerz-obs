// SPDX-License-Identifier: GPL-2.0-or-later
// A disposable OBS config directory, with the real renderer and the drawn source.
#pragma once

static QByteArray bytes(const QString &path)
{
    QFile file(path);
    check(file.open(QIODevice::ReadOnly), "read a gallery file");
    return file.readAll();
}
// What the gallery folder holds besides designs.
static QStringList hidden(const QString &pattern)
{
    return QDir(face::test_folder).entryList({pattern}, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
}

struct Hotkey {
    obs_hotkey_id id = OBS_INVALID_HOTKEY_ID;
    std::string description;
    unsigned all = 0; // face shortcuts of this camera
    std::vector<obs_key_t> keys;
};
// The shortcut of one camera, as OBS has it.
static Hotkey hotkey(obs_source_t *on, const char *name)
{
    struct Find {
        obs_source_t *on;
        const char *name;
        Hotkey found;
    } find{on, name, {}};
    obs_enum_hotkeys([](void *data, obs_hotkey_id id, obs_hotkey_t *key) {
        auto &find = *static_cast<Find *>(data);
        if (obs_hotkey_get_registerer_type(key) != OBS_HOTKEY_REGISTERER_SOURCE ||
            !obs_weak_source_references_source(static_cast<obs_weak_source_t *>(obs_hotkey_get_registerer(key)), find.on) ||
            strncmp(obs_hotkey_get_name(key), "streamerz.face.", 15))
            return true;
        ++find.found.all;
        if (!strcmp(obs_hotkey_get_name(key) + 15, find.name)) {
            check(find.found.id == OBS_INVALID_HOTKEY_ID, "each shortcut once");
            find.found.id = id;
            find.found.description = obs_hotkey_get_description(key);
        }
        return true;
    }, &find);
    obs_enum_hotkey_bindings([](void *data, size_t, obs_hotkey_binding_t *binding) {
        auto &found = *static_cast<Hotkey *>(data);
        if (obs_hotkey_binding_get_hotkey_id(binding) == found.id)
            found.keys.push_back(obs_hotkey_binding_get_key_combination(binding).key);
        return true;
    }, &find.found);
    return find.found;
}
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
    check(says(save("Cake", "face/looks/cat.json"), "invalid"), "a look doesn't replace an effect");
    check(says(save("Bad", "face/looks/lynx.png"), "invalid"), "reject bad JSON");
    check(says(save("Bad", "face/looks/cat.json", true), "invalid"), "reject bad GLB");
    check(says(ask(R"({"op":"save_design","name":"Bad","art":"{\"image\":\"../bad.png\"}"})"), "invalid"), "no traversal");
    check(says(ask(R"({"op":"looks","look":"obs_cat"})"), "lynx.png"), "return the design");
    check(says(ask(R"({"op":"looks","effect":"obs_cake"})"), "duration"), "return the effect");
    check(says(ask(R"({"op":"check","layers":[{"look":"obs_gold"},{"look":"obs_cat"},{"effect":"obs_cake"}]})"), "ready"), "use copies by id");
    check(says(ask(R"({"op":"check","layers":[{"look":"obs_cake"}]})"), "invalid"), "wrong kind");
    check(face::imported(true).items.size() == 3, "three thumbnails");
    const auto full = face::test_folder;
    face::test_folder = QDir().relativeFilePath(full);
    check(QDir::isRelativePath(face::test_folder) && face::imported(true).items.size() == 3, "also in a portable OBS");
    check(says(save("Portable", "face/looks/cat.json"), "obs_portable"), "import there");
    face::remove_design("obs_portable");
    face::test_folder = full;
    check(QDir().mkpath(temp.filePath("Câmera/obs_broken")), "simulate a partial import");
    auto saved = face::imported(true);
    check(saved.items.size() == 3 && saved.broken == std::vector<std::string>{"obs_broken"}, "a broken entry leaves the others alone");
    check(saved.error.find("missing file name.txt") != std::string::npos, "says which file is missing");
    face::remove_design("obs_broken");
    check(face::imported().error.empty(), "a broken entry can be removed");
    check(hidden(".removed-*").isEmpty(), "a removed design leaves the disk");

    // The same name again updates the design. Whatever fails leaves the old one as it was.
    const auto cat = face::test_folder + "/obs_cat";
    const auto design = bytes(cat + "/design.json"), preview = bytes(cat + "/preview.png");
    auto untouched = [&] {
        return bytes(cat + "/design.json") == design && bytes(cat + "/preview.png") == preview && QFileInfo::exists(cat + "/lynx.png") &&
               face::imported(true).items.size() == 3 && hidden(".old-*").isEmpty() && hidden(".removed-*").isEmpty() &&
               hidden(".import-*").isEmpty();
    };
    check(says(save("Cat", "face/looks/lynx.png"), "invalid") && untouched(), "bad JSON keeps the old design");
    check(says(save("Cat", "face/looks/cat.json", true), "invalid") && untouched(), "a bad model keeps the old design");
    {
        QFile half(temp.filePath("half.json"));
        check(half.open(QIODevice::WriteOnly) && half.write(R"({"image":"not-there.png","on":"nose"})") > 0, "a design without its file");
        half.close();
        check(says(save("Cat", half.fileName().toUtf8().constData()), "invalid") && untouched(), "half an import keeps the old design");
    }
    check(says(save("Cat", "face/looks/cat.json"), "obs_cat"), "update a design");
    check(bytes(cat + "/design.json") != design && bytes(cat + "/preview.png") != preview, "with its new preview");
    check(!QFileInfo::exists(cat + "/lynx.png") && face::imported(true).items.size() == 3, "nothing of the old one stays");
    check(hidden(".old-*").isEmpty() && hidden(".removed-*").isEmpty(), "the replaced one leaves the disk");

    // A crash between the two renames of an update.
    const QString aside = face::test_folder + "/.old-obs_cat-" + QString(32, 'a');
    check(QDir().rename(cat, aside), "only the old one is left");
    check(face::imported(true).items.size() == 3 && QFileInfo::exists(cat + "/design.json") && hidden(".old-*").isEmpty(),
          "it comes back");
    check(QDir().mkpath(aside), "both are left");
    face::imported();
    face::sweep();
    check(QFileInfo::exists(cat + "/design.json") && hidden(".old-*").isEmpty() && hidden(".removed-*").isEmpty(), "the old one goes");

    // What a crash left of a removal goes too. Nothing outside the folder does, also through a link.
    const auto outside = temp.filePath("outside");
    check(QDir().mkpath(outside + "/inner") && QDir().mkpath(face::test_folder + "/.removed-obs_left-1/inner"), "left by a crash");
    for (auto &path : {outside + "/keep.txt", outside + "/inner/keep.txt", face::test_folder + "/.removed-obs_left-1/inner/file",
                       face::test_folder + "/notes.txt"}) {
        QFile file(path);
        check(file.open(QIODevice::WriteOnly) && file.write("x") == 1, "a file");
    }
    {
        // Windows may refuse to make links.
        std::error_code error;
        std::filesystem::create_directory_symlink(face::disk(outside), face::disk(face::test_folder + "/.removed-obs_left-1/link"), error);
        std::filesystem::create_directory_symlink(face::disk(outside), face::disk(face::test_folder + "/.removed-link"), error);
        std::filesystem::create_directory_symlink(face::disk(outside), face::disk(face::test_folder + "/.import-link"), error);
    }
    face::sweep();
    check(hidden(".removed-*").isEmpty(), "leftovers of a removal go");
    check(QFileInfo::exists(outside + "/keep.txt") && QFileInfo::exists(outside + "/inner/keep.txt"), "a link is not followed");
    check(QFileInfo::exists(face::test_folder + "/notes.txt") && face::imported(true).items.size() == 3, "other files stay");
    QFile::remove(face::test_folder + "/.import-link");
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
    // On Windows os_sleep_ms(1) is no sleep at all.
    auto settled = [] {
        for (int i = 0; i < 5000; ++i) {
            {
                std::lock_guard guard(filter()->lock);
                if (!filter()->pending)
                    return;
            }
            os_sleep_ms(2);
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
    // The shortcuts are the camera's, also for a filter OBS loaded or a request added: the fixed ones, one for
    // each effect that came with the filters and one for each imported effect.
    const unsigned fixed = 5 + unsigned(std::size(face::effects));
    check(hotkey(camera, "play.obs_cake").all == fixed + 1, "a shortcut for the imported effect");
    check(hotkey(camera, "play.obs_cake").description == "Streamerz: play Cake", "by its name");
    check(hotkey(camera, "play.obs_cat").id == OBS_INVALID_HOTKEY_ID, "none for a look");
    {
        auto parent = obs_filter_get_parent(filter()->self);
        std::unique_ptr<obs_source_t, decltype(&obs_source_release)> self(obs_source_get_ref(filter()->self), obs_source_release);
        obs_source_filter_remove(parent, self.get());
        check(!hotkey(camera, "play").all, "gone with the filter");
        obs_source_filter_add(parent, self.get());
        check(hotkey(camera, "play").all == fixed + 1, "back with it");
    }
    // OBS never puts a filter it removed back as it was: the camera gets a new one for the rest.
    ask(R"({"op":"off"})");
    obs_wait_for_destroy_queue();
    check(says(put("cat"), "ready") && hotkey(camera, "play").all == fixed + 1, "a new filter has them");
    settled();
    check(says(save("Splash", "face/effects/tomato.json"), "obs_splash"), "import another effect");
    check(hotkey(camera, "play.obs_splash").all == fixed + 2, "its shortcut at once");

    // Keys a person gave a shortcut are in the scene collection, and come back when OBS starts again.
    obs_key_combination_t combo{0, OBS_KEY_F13};
    obs_hotkey_load_bindings(hotkey(camera, "play.obs_splash").id, &combo, 1);
    auto restarted = [&] {
        auto saved = obs_save_source(camera);
        obs_data_set_string(saved, "name", "Restarted");
        obs_data_erase(saved, "uuid");
        // As a new OBS: nothing known until the module reads the gallery.
        face::importedShots.clear();
        face::imported();
        auto loaded = obs_load_source(saved);
        obs_data_release(saved);
        check(loaded, "load the scene");
        obs_wait_for_destroy_queue();
        auto found = hotkey(loaded, "play.obs_splash");
        auto child = obs_source_get_filter_by_name(loaded, face::title);
        auto &copy = *static_cast<face::Filter *>(obs_obj_get_data(child));
        for (unsigned i = 0; i < 5000; ++i) {
            {
                std::lock_guard guard(copy.lock);
                if (!copy.pending)
                    break;
            }
            os_sleep_ms(2);
        }
        obs_source_release(child);
        obs_source_release(loaded);
        obs_wait_for_destroy_queue();
        return found;
    };
    check(restarted().keys == std::vector<obs_key_t>{OBS_KEY_F13}, "its key is kept across a restart");

    // An update keeps the shortcut and its keys, under the new name.
    const auto before = hotkey(camera, "play.obs_splash").id;
    check(says(save("SPLASH", "face/effects/pie.json"), "obs_splash"), "update the effect");
    auto updated = hotkey(camera, "play.obs_splash");
    check(updated.id == before && updated.keys == std::vector<obs_key_t>{OBS_KEY_F13}, "the same shortcut after an update");
    check(updated.description == "Streamerz: play SPLASH", "with the new name");
    check(restarted().keys == std::vector<obs_key_t>{OBS_KEY_F13}, "and after the next restart");

    // A damaged one keeps its shortcut: it can be imported again.
    check(QFile::rename(face::test_folder + "/obs_splash/name.txt", temp.filePath("name.txt")), "damage it");
    face::imported();
    check(hotkey(camera, "play.obs_splash").id == before, "a damaged effect keeps its shortcut");
    check(QFile::rename(temp.filePath("name.txt"), face::test_folder + "/obs_splash/name.txt"), "repair it");

    // Pressing it plays it.
    obs_hotkey_enable_callback_rerouting(true);
    obs_hotkey_trigger_routed_callback(before, true);
    settled();
    check(says(ask(R"({"op":"status"})"), "obs_splash"), "the key plays the effect");
    obs_hotkey_trigger_routed_callback(before, false);
    perform("stop");
    face::remove_design("obs_splash");
    check(hotkey(camera, "play.obs_splash").id == OBS_INVALID_HOTKEY_ID && hotkey(camera, "play").all == fixed + 1,
          "its shortcut goes with it");
    face::remove_design("obs_cake");
    check(!says(ask(R"({"op":"looks"})"), "obs_cake"), "removed");
    check(says(ask(R"({"op":"check","layers":[{"effect":"obs_cake"}]})"), "invalid"), "no longer playable");
    check(hotkey(camera, "play").all == fixed && hidden(".removed-*").isEmpty(), "gone from the shortcuts and the disk");
}
