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
    check(hidden(".removed-*").isEmpty(), "gone from the disk");
}
