// SPDX-License-Identifier: GPL-2.0-or-later
// What only OBS's window can do, done through it, on its own thread: showing scenes made from outside in
// Aitum Vertical's lists, and adding, changing or removing a transition (neither OBS's API nor
// obs-websocket can). The window's own steps run as if the streamer clicked them, without its dialogs.
#include "streamerz.h"
#include <obs-frontend-api.h>
#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QEvent>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QTimer>
#include <QWidget>
#include <algorithm>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace {
bool is(const QObject *object, const char *name)
{
    return !strcmp(object->metaObject()->className(), name);
}

QWidget *window()
{
    return static_cast<QWidget *>(obs_frontend_get_main_window());
}

void on_window(const std::function<void()> &work)
{
    obs_queue_task(
        OBS_TASK_UI, [](void *work) { (*static_cast<const std::function<void()> *>(work))(); },
        const_cast<std::function<void()> *>(&work), true);
}

#if LIBOBS_API_MAJOR_VER >= 31
using Names = std::vector<QString>;

// The scenes of every canvas but the main one.
std::vector<Names> vertical_scenes()
{
    std::vector<Names> all;
    obs_enum_canvases(
        [](void *param, obs_canvas_t *canvas) {
            obs_canvas_t *main = obs_get_main_canvas();
            const bool skip = canvas == main;
            obs_canvas_release(main);
            if (skip)
                return true;
            Names names;
            obs_canvas_enum_scenes(
                canvas,
                [](void *param, obs_source_t *scene) {
                    static_cast<Names *>(param)->push_back(QString::fromUtf8(obs_source_get_name(scene)));
                    return true;
                },
                &names);
            static_cast<std::vector<Names> *>(param)->push_back(std::move(names));
            return true;
        },
        &all);
    return all;
}

// The canvas a list belongs to: the one that has the most of its scenes. A list known to be of scenes may
// also have none of them yet, when there is only one canvas.
const Names *canvas_of(const std::vector<Names> &canvases, const Names &listed, bool scenes)
{
    const Names *best = nullptr;
    long most = 0;
    for (const auto &names : canvases) {
        const long same =
            std::count_if(listed.begin(), listed.end(),
                          [&](const QString &n) { return std::find(names.begin(), names.end(), n) != names.end(); });
        if (same > most) {
            most = same;
            best = &names;
        }
    }
    return best || !scenes || canvases.size() != 1 ? best : &canvases[0];
}

QString text(QListWidget *list, int row)
{
    return list->item(row)->text();
}
void rename(QListWidget *list, int row, const QString &name)
{
    list->item(row)->setText(name);
}
void take(QListWidget *list, int row)
{
    delete list->takeItem(row);
}
QString text(QComboBox *list, int row)
{
    return list->itemText(row);
}
void rename(QComboBox *list, int row, const QString &name)
{
    list->setItemText(row, name);
}
void take(QComboBox *list, int row)
{
    list->removeItem(row);
}

// Makes one of Aitum's lists hold its canvas's scenes, in the order it already has. It hears of a scene
// only when it makes, loads or loses it. Returns how many rows changed.
template <class List> int follow(List *list, const std::vector<Names> &canvases, bool scenes)
{
    const auto has = [](const Names &names, const QString &name) {
        return std::find(names.begin(), names.end(), name) != names.end();
    };
    Names listed, missing;
    for (int i = 0; i < list->count(); i++)
        listed.push_back(text(list, i));
    const Names *names = canvas_of(canvases, listed, scenes);
    if (!names)
        return 0;
    std::vector<int> gone;
    for (size_t i = 0; i < listed.size(); i++) {
        if (!has(*names, listed[i]))
            gone.push_back(static_cast<int>(i));
    }
    for (const auto &name : *names) {
        if (!has(listed, name))
            missing.push_back(name);
    }
    // Aitum switches its scene when the picked row changes: this must not look like that.
    const QSignalBlocker quiet(list);
    const int changed = static_cast<int>(std::max(gone.size(), missing.size()));
    if (gone.size() == 1 && missing.size() == 1) {
        rename(list, gone[0], missing[0]);
        return changed;
    }
    for (size_t i = gone.size(); i-- > 0;)
        take(list, gone[i]);
    for (const auto &name : missing)
        list->addItem(name);
    return changed;
}
#endif

// Answers the dialogs one of OBS's own steps opens, before they are drawn.
class Answers : public QObject {
public:
    Answers(QString name) : name(std::move(name)) { qApp->installEventFilter(this); }
    ~Answers() override { qApp->removeEventFilter(this); }

protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        auto *dialog = event->type() == QEvent::Polish || event->type() == QEvent::Show ? qobject_cast<QDialog *>(object)
                                                                                      : nullptr;
        if (!dialog || !ours(dialog))
            return false;
        dialog->setAttribute(Qt::WA_DontShowOnScreen);
        if (event->type() == QEvent::Show)
            QTimer::singleShot(0, dialog, [this, dialog] { answer(dialog); });
        return false;
    }

private:
    QString name;

    static bool ours(const QDialog *dialog)
    {
        return is(dialog, "NameDialog") || is(dialog, "OBSBasicProperties") || is(dialog, "QMessageBox");
    }
    void answer(QDialog *dialog)
    {
        if (auto *box = qobject_cast<QMessageBox *>(dialog)) {
            for (auto *button : box->buttons()) {
                if (box->buttonRole(button) == QMessageBox::YesRole)
                    return button->click();
            }
            return box->reject();
        }
        auto *line = is(dialog, "NameDialog") ? dialog->findChild<QLineEdit *>() : nullptr;
        if (!line)
            return static_cast<void>(dialog->close());
        // Asked again: OBS refused the name.
        if (line->text() == name || name.isEmpty())
            return dialog->reject();
        line->setText(name);
        name.clear();
        dialog->accept();
    }
};

obs_source_t *transition(const char *name)
{
    obs_frontend_source_list all{};
    obs_frontend_get_transitions(&all);
    obs_source_t *found = nullptr;
    for (size_t i = 0; i < all.sources.num && !found; i++) {
        const char *other = obs_source_get_name(all.sources.array[i]);
        if (other && !strcmp(other, name))
            found = obs_source_get_ref(all.sources.array[i]);
    }
    obs_frontend_source_list_free(&all);
    return found;
}

// What OBS holds afterwards, so Streamerz never trusts what it sent.
void describe(obs_data_t *out, obs_source_t *source)
{
    obs_data_set_string(out, "name", obs_source_get_name(source));
    obs_data_set_string(out, "uuid", obs_source_get_uuid(source));
    obs_data_set_string(out, "kind", obs_source_get_id(source));
    obs_data_set_bool(out, "configurable", obs_source_configurable(source));
    obs_data_t *settings = obs_source_get_settings(source);
    obs_data_set_obj(out, "settings", settings);
    obs_data_release(settings);
}

bool on_air()
{
    return obs_frontend_streaming_active() || obs_frontend_recording_active();
}
} // namespace

namespace streamerz {
void aitum_refresh(obs_data_t *, obs_data_t *out, void *)
{
#if LIBOBS_API_MAJOR_VER >= 31
    int changed = 0, lists = 0;
    on_window([&] {
        const auto canvases = vertical_scenes();
        for (auto *widget : window() ? window()->findChildren<QWidget *>() : QList<QWidget *>{}) {
            if (is(widget, "CanvasScenesDock")) {
                if (auto *list = widget->findChild<QListWidget *>()) {
                    lists++;
                    changed += follow(list, canvases, true);
                }
            } else if (is(widget, "CanvasDock")) {
                // The list on the dock itself, in Aitum's older layout. Stream Suite has a dock of this name
                // too, with other lists on it.
                for (auto *combo : widget->findChildren<QComboBox *>(QString(), Qt::FindDirectChildrenOnly)) {
                    lists++;
                    changed += follow(combo, canvases, false);
                }
            }
        }
    });
    obs_data_set_int(out, "changed", changed);
    obs_data_set_string(out, "state", lists ? "ready" : "no_list");
#else
    obs_data_set_string(out, "state", "unsupported");
#endif
}

void transitions(obs_data_t *, obs_data_t *out, void *)
{
    obs_data_array_t *rows = obs_data_array_create();
    on_window([&] {
        obs_frontend_source_list all{};
        obs_frontend_get_transitions(&all);
        for (size_t i = 0; i < all.sources.num; i++) {
            obs_data_t *row = obs_data_create();
            describe(row, all.sources.array[i]);
            obs_data_array_push_back(rows, row);
            obs_data_release(row);
        }
        obs_frontend_source_list_free(&all);
    });
    obs_data_set_array(out, "transitions", rows);
    obs_data_array_release(rows);
    obs_data_set_string(out, "state", "ready");
}

void transition_set(obs_data_t *in, obs_data_t *out, void *)
{
    const std::string name = obs_data_get_string(in, "name"), kind = obs_data_get_string(in, "kind");
    obs_data_t *settings = obs_data_get_obj(in, "settings");
    const char *state = "failed";
    // No spaces at the ends: OBS drops them, and the name would not be found again.
    const QString wanted = QString::fromStdString(name);
    if (name.empty() || name.size() > 170 || wanted.trimmed() != wanted) {
        state = "invalid";
    } else {
        on_window([&] {
            obs_source_t *source = transition(name.c_str());
            if (source && !kind.empty() && kind != obs_source_get_id(source)) {
                state = "conflict";
            } else if (source && !obs_source_configurable(source)) {
                state = "conflict";
            } else if (!source && kind.empty()) {
                state = "no_transition";
            } else if (!source && !obs_is_source_configurable(kind.c_str())) {
                state = "invalid";
            } else {
                if (!source) {
                    // OBS picks the transition it just made: the streamer's own choice is put back.
                    obs_source_t *current = obs_frontend_get_current_transition();
                    const Answers answers(wanted);
                    if (!window() || !QMetaObject::invokeMethod(window(), "AddTransition", Qt::DirectConnection,
                                                                Q_ARG(const char *, kind.c_str())))
                        state = "unsupported";
                    for (auto *dialog : window() ? window()->findChildren<QDialog *>() : QList<QDialog *>{}) {
                        if (is(dialog, "OBSBasicProperties") && dialog->testAttribute(Qt::WA_DontShowOnScreen))
                            dialog->close();
                    }
                    if (current)
                        obs_frontend_set_current_transition(current);
                    obs_source_release(current);
                    source = transition(name.c_str());
                }
                if (source) {
                    if (settings)
                        obs_source_update(source, settings);
                    describe(out, source);
                    obs_frontend_save();
                    state = "ready";
                }
            }
            obs_source_release(source);
        });
    }
    obs_data_release(settings);
    obs_data_set_string(out, "state", state);
}

void transition_remove(obs_data_t *in, obs_data_t *out, void *)
{
    const std::string name = obs_data_get_string(in, "name");
    const char *state = "no_transition";
    on_window([&] {
        obs_source_t *source = transition(name.c_str());
        if (!source)
            return;
        obs_source_t *current = obs_frontend_get_current_transition();
        // OBS removes only the picked one. Picking another during a stream would show on it.
        if (!obs_source_configurable(source)) {
            state = "conflict";
        } else if (on_air()) {
            state = "busy";
        } else {
            obs_frontend_set_current_transition(source);
            const Answers answers({});
            state = window() && QMetaObject::invokeMethod(window(), "on_transitionRemove_clicked", Qt::DirectConnection)
                        ? "failed"
                        : "unsupported";
            if (current && current != source)
                obs_frontend_set_current_transition(current);
            if (obs_source_t *left = transition(name.c_str())) {
                obs_source_release(left);
            } else {
                obs_frontend_save();
                state = "ready";
            }
        }
        obs_source_release(current);
        obs_source_release(source);
    });
    obs_data_set_string(out, "state", state);
}
} // namespace streamerz
