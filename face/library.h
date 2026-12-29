// SPDX-License-Identifier: GPL-2.0-or-later
// Only author files and a preview of the mannequin belong here. No camera or filter is needed.
#pragma once
#include "thumbnail.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QImageReader>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QUuid>

namespace face
{
#ifdef STREAMERZ_FACE_TEST
static QString test_folder;
#endif

static QString library()
{
#ifdef STREAMERZ_FACE_TEST
    auto dir = test_folder;
#else
    auto path = obs_module_config_path("gallery");
    auto dir = QString::fromUtf8(path);
    bfree(path);
#endif
    // A portable OBS says where it is from its own folder. Files are only read by their full path.
    return dir.isEmpty() ? dir : QDir::cleanPath(QDir(dir).absolutePath());
}

static bool personal(const std::string &key)
{
    return key.size() > 4 && key.size() <= 64 && key.rfind("obs_", 0) == 0 &&
           key.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == std::string::npos;
}

static QString folder_for(const std::string &key)
{
    auto dir = library();
    if (dir.isEmpty() || !personal(key))
        throw std::runtime_error("unknown gallery id");
    auto folder = QDir(dir).filePath(QString::fromStdString(key));
    if (QFileInfo(folder).isSymLink())
        throw std::runtime_error("use a folder inside the gallery");
    return folder;
}

struct Design {
    std::string key, name, group, text;
    bool effect = false;
    QImage image;
};

// Held while a design is read or its folder moves, so nobody sees half of one. Never taken to draw a picture.
static std::mutex gallery_lock;

static std::filesystem::path disk(const QString &path)
{
    return asset_path(path.toStdString());
}

// Out of the gallery at once. The files themselves go with the next sweep().
static bool discard(const QString &folder, const std::string &key)
{
    return QDir().rename(folder, library() + "/.removed-" + QString::fromStdString(key) + "-" + QUuid::createUuid().toString(QUuid::Id128));
}

// Only what the add-on itself left in its own folder. A link is removed, what it points to is not.
static void sweep()
{
    auto root = library();
    if (root.isEmpty())
        return;
    std::error_code error;
    std::vector<std::filesystem::path> gone;
    for (auto it = std::filesystem::directory_iterator(disk(root), error); !error && it != std::filesystem::directory_iterator();
         it.increment(error)) {
        auto name = asset_name(it->path().filename());
        if (name.rfind(".removed-", 0) == 0)
            gone.push_back(it->path());
        // What a crash left of an import. One that is still being written is younger.
        else if (name.rfind(".import-", 0) == 0 && !it->is_symlink(error) &&
                 QFileInfo(QString::fromStdString(asset_name(it->path()))).lastModified().secsTo(QDateTime::currentDateTime()) > 3600)
            gone.push_back(it->path());
    }
    // One that is held open now goes another time.
    for (auto &path : gone)
        std::filesystem::remove_all(path, error);
}

// A crash between the two renames of an update: the old design comes back, or goes if the new one is there.
// Under gallery_lock.
static void settle()
{
    auto root = library();
    if (root.isEmpty())
        return;
    for (auto &name : QDir(root).entryList({".old-obs_*"}, QDir::Dirs | QDir::Hidden | QDir::NoSymLinks)) {
        // ".old-" before the id, "-" and 32 characters after it.
        auto key = name.mid(5, name.size() - 38).toStdString();
        if (!personal(key))
            continue;
        auto old = root + "/" + name, target = root + "/" + QString::fromStdString(key);
        if (QFileInfo::exists(target))
            discard(old, key);
        else
            QDir().rename(old, target);
    }
}

static std::string contents(const QString &file, size_t limit)
{
    if (QFileInfo(file).isSymLink())
        throw std::runtime_error("use a file inside the gallery");
    if (!QFileInfo(file).isFile())
        throw std::runtime_error("missing file " + QFileInfo(file).fileName().toStdString());
    auto data = asset_bytes(file.toStdString(), limit);
    return {data.begin(), data.end()};
}

static Design stored(const std::string &key, bool preview)
{
    auto folder = folder_for(key);
    Design entry;
    entry.key = key;
    entry.name = contents(folder + "/name.txt", 192);
    entry.text = contents(folder + "/design.json", 65536);
    auto json = Json::parse(entry.text);
    entry.effect = bool(json["effect"]);
    entry.group = json["group"].text;
    if (preview) {
        auto file = folder + "/preview.png";
        QImageReader reader(file, "png");
        if (QFileInfo(file).isSymLink() || !QFileInfo(file).isFile() || QFileInfo(file).size() > 256 * 1024 ||
            reader.size() != QSize(tile, tile) || !reader.read(&entry.image))
            throw std::runtime_error("missing or damaged preview");
    }
    return entry;
}

struct Library {
    std::vector<Design> items;
    std::vector<std::string> broken;
    std::string error;
};

// The shortcuts of every camera follow the effects that are there (standalone.h).
static void shortcuts_follow(const Library &);

static Library imported(bool preview = false)
{
    Library result;
    auto root = library();
    if (root.isEmpty())
        return result;
    std::lock_guard guard(gallery_lock);
    settle();
    for (auto &file : QDir(root).entryList({"obs_*"}, QDir::Dirs | QDir::NoSymLinks, QDir::Name)) {
        auto key = file.toStdString();
        try {
            result.items.push_back(stored(key, preview));
        } catch (const std::exception &error) {
            result.broken.push_back(key);
            if (result.error.empty())
                result.error = key + ": " + error.what();
        }
    }
    shortcuts_follow(result);
    return result;
}

// On disk when this returns: an update deletes the design it replaces.
static void write_new(const QString &path, const char *data, size_t size)
{
    QSaveFile file(path);
    if (QFileInfo::exists(path) || !file.open(QIODevice::WriteOnly) || file.write(data, qint64(size)) != qint64(size) || !file.commit())
        throw std::runtime_error("cannot write the gallery file");
}

// The staged folder takes the place of the design with its id, if there is one. Whatever fails, one of the two is there.
static void install(const QString &stage, const std::string &key, bool effect)
{
    std::lock_guard guard(gallery_lock);
    settle();
    auto target = folder_for(key);
    QString old;
    if (QFileInfo::exists(target)) {
        // A look doesn't turn into an effect: scenes and shortcuts name it for what it is. A damaged one is neither.
        bool other = false;
        try {
            other = stored(key, false).effect != effect;
        } catch (const std::exception &) {
        }
        if (other)
            throw std::runtime_error("that name is taken");
        old = library() + "/.old-" + QString::fromStdString(key) + "-" + QUuid::createUuid().toString(QUuid::Id128);
        if (!QDir().rename(target, old))
            throw std::runtime_error("cannot save the design, check its name and the folder");
    }
    if (!QDir().rename(stage, target)) {
        if (!old.isEmpty())
            QDir().rename(old, target);
        throw std::runtime_error("cannot save the design, check its name and the folder");
    }
    if (!old.isEmpty())
        discard(old, key);
}

// Validate the exact bytes being installed. A directory rename publishes the complete set at once.
static Design save_design(QString name, std::string text, const std::string &path, const std::string &model,
                          const std::string &anchor)
{
    name = name.simplified();
    if (name.isEmpty() || name.toUtf8().size() > 192)
        throw std::runtime_error("give a short name");
    if (text.empty() + path.empty() + model.empty() != 2 || text.size() > 65536)
        throw std::runtime_error("give one design, model or art");
    Design entry;
    entry.name = name.toStdString();
    entry.key = "obs_";
    // "João" is joao: an accent goes, its letter stays.
    for (auto letter : name.toLower().normalized(QString::NormalizationForm_D)) {
        if (letter.isMark())
            continue;
        auto c = letter.toLatin1();
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            entry.key += c;
        else if (entry.key.back() != '_')
            entry.key += '_';
        if (entry.key.size() == 64)
            break;
    }
    while (entry.key.size() > 4 && entry.key.back() == '_')
        entry.key.pop_back();
    if (entry.key.size() == 4)
        entry.key += name.toUtf8().toHex().left(60).toStdString();
    folder_for(entry.key);
    if (!path.empty())
        text = contents(QString::fromStdString(path), 65536);
    if (!model.empty()) {
        auto place = anchor.empty() ? "eyes" : anchor;
        auto &all = places();
        if (std::none_of(all.begin(), all.end(), [&](auto &p) { return p.name == place; }))
            throw std::runtime_error("unknown anchor");
        text = R"({"model":"model.glb","fit":true,"on":")" + place + "\"}";
    }
    auto json = Json::parse(text);
    if (!QDir().mkpath(library()))
        throw std::runtime_error("cannot create the gallery folder");
    QTemporaryDir stage(library() + "/.import-XXXXXX");
    if (!stage.isValid())
        throw std::runtime_error("cannot create the design folder");
    if (!model.empty()) {
        auto bytes = asset_bytes(model, 8388608);
        write_new(stage.filePath("model.glb"), reinterpret_cast<const char *>(bytes.data()), bytes.size());
    } else if (!path.empty()) {
        // Copy only assets the author actually used, with the same path checks as a live design.
        auto resolved = json;
        variables(resolved, {});
        for (auto field : {"image", "model"}) {
            if (!resolved[field])
                continue;
            auto &file = resolved[field].text;
            auto bytes = local_asset(path, file);
            write_new(stage.filePath(QString::fromStdString(file)), reinterpret_cast<const char *>(bytes.data()), bytes.size());
        }
    }
    auto source = stage.filePath("design.json");
    write_new(source, text.data(), text.size());
    write_new(stage.filePath("name.txt"), entry.name.data(), entry.name.size());
    auto look = design_file(source.toStdString());
    entry.effect = look.duration > 0;
    entry.image = thumbnail(std::move(look));
    QSaveFile file(stage.filePath("preview.png"));
    if (QFileInfo::exists(file.fileName()) || !file.open(QIODevice::WriteOnly) || !entry.image.save(&file, "PNG") || !file.commit())
        throw std::runtime_error("cannot save the preview");
    install(stage.path(), entry.key, entry.effect);
    stage.setAutoRemove(false);
    imported();
    sweep();
    return entry;
}

// Gone from the gallery at once, then from the disk. A crash in between leaves the rest to the next sweep.
static void remove_design(const std::string &key)
{
    {
        std::lock_guard guard(gallery_lock);
        settle();
        if (!discard(folder_for(key), key))
            throw std::runtime_error("cannot remove the design");
    }
    imported();
    sweep();
}
} // namespace face
