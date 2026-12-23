// SPDX-License-Identifier: GPL-2.0-or-later
// The transitions of Aitum Vertical's canvas. Aitum keeps a list of its own, apart from OBS's, and has no
// request for it: its dock's own steps run here as if the streamer clicked them. Picking a row puts it on the
// canvas, where its settings can be changed (a stinger has another film there, as tall as the canvas). Its
// "copy from main" isn't used: until OBS starts again both would have one set of settings between them. A
// vertical scene's own transition is in the scene's private settings, where Aitum's menu keeps it.
#include "streamerz.h"
#if LIBOBS_API_MAJOR_VER >= 31
#include "window.h"
#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QEvent>
#include <QMenu>
#include <QTimer>
#include <obs-frontend-api.h>
#include <cstring>
#include <string>

namespace {
using namespace streamerz;

// Picks a row of the menu Aitum opens, before it is drawn: the one with this text.
class Choice : public QObject {
public:
    bool done = false;

    Choice(QWidget *from, QString row) : dock(from), text(std::move(row)) { qApp->installEventFilter(this); }
    ~Choice() override { qApp->removeEventFilter(this); }

protected:
    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (event->type() != QEvent::Polish && event->type() != QEvent::Show)
            return false;
        auto *menu = qobject_cast<QMenu *>(object);
        if (!menu || menu->parentWidget() != dock)
            return false;
        menu->setAttribute(Qt::WA_DontShowOnScreen);
        if (event->type() == QEvent::Show)
            QTimer::singleShot(0, this, [this, menu] { choose(menu); });
        return false;
    }

private:
    QWidget *dock;
    QString text;

    void choose(QMenu *menu)
    {
        for (auto *row : menu->actions()) {
            if (!row->menu() && row->isEnabled() && row->text() == text) {
                done = true;
                row->trigger();
                break;
            }
        }
        menu->close();
    }
};

struct Size {
    uint32_t width, height;
};

bool size_of(obs_data_t *in, Size &size)
{
    const long long width = obs_data_get_int(in, "width"), height = obs_data_get_int(in, "height");
    size = {static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
    return width > 0 && height > 0 && width <= 16384 && height <= 16384;
}

// The canvas of this size that isn't OBS's own, with a reference.
obs_canvas_t *canvas_of(Size size)
{
    struct Search {
        Size size;
        obs_canvas_t *found;
    } search{size, nullptr};
    obs_enum_canvases(
        [](void *param, obs_canvas_t *canvas) {
            auto &search = *static_cast<Search *>(param);
            obs_canvas_t *main = obs_get_main_canvas();
            obs_video_info info{};
            if (canvas != main && obs_canvas_get_video_info(canvas, &info) && info.base_width == search.size.width &&
                info.base_height == search.size.height)
                search.found = obs_canvas_get_ref(canvas);
            obs_canvas_release(main);
            return !search.found;
        },
        &search);
    return search.found;
}

// Aitum's list and its two buttons.
struct Dock {
    QWidget *widget = nullptr;
    QComboBox *list = nullptr;

    explicit operator bool() const { return list; }
    bool has(const QString &name) const { return list->findText(name, Qt::MatchExactly | Qt::MatchCaseSensitive) >= 0; }
    // Aitum puts the picked one on its canvas at once.
    void pick(const QString &name) const
    {
        list->setCurrentIndex(list->findText(name, Qt::MatchExactly | Qt::MatchCaseSensitive));
    }
    QAbstractButton *button(const char *text) const
    {
        const QString name = QString::fromUtf8(obs_frontend_get_locale_string(text));
        for (auto *one : widget->findChildren<QAbstractButton *>()) {
            if (one->accessibleName() == name)
                return one;
        }
        return nullptr;
    }
};

Dock dock()
{
    for (auto *widget : window() ? window()->findChildren<QWidget *>() : QList<QWidget *>{}) {
        if (is(widget, "CanvasTransitionsDock"))
            return {widget, widget->findChild<QComboBox *>()};
    }
    return {};
}

// The transition the canvas has now, when it is the one of this name.
obs_source_t *on_canvas(obs_canvas_t *canvas, const std::string &name)
{
    obs_source_t *source = obs_canvas_get_channel(canvas, 0);
    if (source && obs_source_get_type(source) == OBS_SOURCE_TYPE_TRANSITION && name == obs_source_get_name(source))
        return source;
    obs_source_release(source);
    return nullptr;
}

const char *remove(const Dock &d, const QString &name)
{
    if (!d.has(name))
        return "no_transition";
    if (obs_frontend_streaming_active() || obs_frontend_recording_active())
        return "busy";
    auto *button = d.button("Basic.RemoveTransition");
    if (!button)
        return "unsupported";
    const QString before = d.list->currentText();
    d.pick(name);
    {
        const Answers answers({});
        button->click();
    }
    if (before != name)
        d.pick(before);
    // Aitum keeps its own fade and cut.
    return d.has(name) ? "conflict" : "ready";
}

// Adds one of this kind, which Aitum picks at once.
const char *add(const Dock &d, const QString &name, const char *kind)
{
    auto *button = d.button("Basic.AddTransition");
    const char *shown = *kind && obs_is_source_configurable(kind) ? obs_source_get_display_name(kind) : nullptr;
    if (!button || !shown)
        return button ? "invalid" : "unsupported";
    const Choice choice(d.widget, QString::fromUtf8(shown));
    const Answers answers(name);
    button->click();
    close_properties();
    return choice.done && d.has(name) ? "ready" : "failed";
}

const char *change(const Dock &d, obs_canvas_t *canvas, const std::string &name, std::string kind,
                   obs_data_t *settings, bool use, obs_source_t *main)
{
    const QString wanted = QString::fromStdString(name);
    if (kind.empty() && main)
        kind = obs_source_get_id(main);
    if (!d.has(wanted)) {
        if (kind.empty())
            return "no_transition";
        if (const char *state = add(d, wanted, kind.c_str()); strcmp(state, "ready") != 0)
            return state;
        // It begins as OBS's own of that name is.
        obs_source_t *source = main && kind == obs_source_get_id(main) ? on_canvas(canvas, name) : nullptr;
        obs_data_t *like = source ? obs_source_get_settings(main) : nullptr;
        if (source)
            obs_source_update(source, like);
        obs_data_release(like);
        obs_source_release(source);
    }
    if (!settings && !use)
        return "ready";
    d.pick(wanted);
    obs_source_t *source = on_canvas(canvas, name);
    if (!source)
        return "failed";
    const char *state = "ready";
    if (settings) {
        obs_data_t *its = obs_source_get_settings(source), *mains = main ? obs_source_get_settings(main) : nullptr;
        if (!obs_source_configurable(source) || (!kind.empty() && kind != obs_source_get_id(source)))
            state = "conflict";
        else if (its == mains)
            state = "shared";
        else
            obs_source_update(source, settings);
        obs_data_release(mains);
        obs_data_release(its);
    }
    obs_source_release(source);
    return state;
}

const char *set(obs_canvas_t *canvas, const std::string &name, const std::string &kind, obs_data_t *settings, bool use)
{
    const Dock d = dock();
    if (!d)
        return "no_list";
    const QString before = d.list->currentText(), wanted = QString::fromStdString(name);
    obs_source_t *main = transition(name.c_str());
    const char *state = change(d, canvas, name, kind, settings, use, main);
    if (!strcmp(state, "shared")) {
        // Copied from OBS's own by hand, and not saved since: one of its own takes its place.
        d.pick(before);
        state = remove(d, wanted);
        if (!strcmp(state, "ready"))
            state = change(d, canvas, name, kind, settings, use, main);
    }
    obs_source_release(main);
    // The streamer's own pick is put back, also after one was added.
    if (!use || strcmp(state, "ready") != 0)
        d.pick(before);
    return state;
}

void describe(obs_canvas_t *canvas, obs_data_t *out)
{
    const Dock d = dock();
    obs_data_array_t *rows = obs_data_array_create();
    for (int i = 0; d && i < d.list->count(); i++) {
        obs_data_t *row = obs_data_create();
        obs_data_set_string(row, "name", d.list->itemText(i).toUtf8().constData());
        obs_data_array_push_back(rows, row);
        obs_data_release(row);
    }
    obs_data_set_array(out, "transitions", rows);
    obs_data_array_release(rows);
    if (d)
        obs_data_set_string(out, "current", d.list->currentText().toUtf8().constData());
    obs_data_array_t *scenes = obs_data_array_create();
    obs_canvas_enum_scenes(
        canvas,
        [](void *param, obs_source_t *scene) {
            obs_data_t *kept = obs_source_get_private_settings(scene);
            const char *name = obs_data_get_string(kept, "transition");
            if (*name) {
                obs_data_t *row = obs_data_create();
                obs_data_set_string(row, "sceneUuid", obs_source_get_uuid(scene));
                obs_data_set_string(row, "transition", name);
                obs_data_set_int(row, "ms", obs_data_get_int(kept, "transition_duration"));
                obs_data_array_push_back(static_cast<obs_data_array_t *>(param), row);
                obs_data_release(row);
            }
            obs_data_release(kept);
            return true;
        },
        scenes);
    obs_data_set_array(out, "scenes", scenes);
    obs_data_array_release(scenes);
}

const char *own(obs_canvas_t *canvas, const char *uuid, const std::string &name, long long ms)
{
    obs_source_t *scene = obs_get_source_by_uuid(uuid);
    obs_canvas_t *its = scene && obs_source_is_scene(scene) ? obs_source_get_canvas(scene) : nullptr;
    const Dock d = dock();
    const char *state = "ready";
    if (!its || its != canvas) {
        state = "no_scene";
    } else if (!name.empty() && (!d || !d.has(QString::fromStdString(name)))) {
        state = "no_transition";
    } else {
        obs_data_t *kept = obs_source_get_private_settings(scene);
        obs_data_set_string(kept, "transition", name.c_str());
        if (ms)
            obs_data_set_int(kept, "transition_duration", ms);
        obs_data_release(kept);
    }
    obs_canvas_release(its);
    obs_source_release(scene);
    return state;
}

// Runs `work` on the window's thread with the canvas the request names.
template <class Work> void with_canvas(obs_data_t *in, obs_data_t *out, bool valid, const Work &work)
{
    Size size{};
    const char *state = "invalid";
    if (size_of(in, size) && valid) {
        on_window([&] {
            obs_canvas_t *canvas = canvas_of(size);
            state = canvas ? work(canvas) : "no_canvas";
            obs_canvas_release(canvas);
        });
    }
    obs_data_set_string(out, "state", state);
}
} // namespace

namespace streamerz {
void vertical_transitions(obs_data_t *in, obs_data_t *out, void *)
{
    with_canvas(in, out, true, [&](obs_canvas_t *canvas) {
        describe(canvas, out);
        return dock() ? "ready" : "no_list";
    });
}

void vertical_transition_set(obs_data_t *in, obs_data_t *out, void *)
{
    const std::string name = obs_data_get_string(in, "name");
    obs_data_t *settings = obs_data_get_obj(in, "settings");
    with_canvas(in, out, !name.empty() && name.size() <= 170 && QString::fromStdString(name).trimmed() == QString::fromStdString(name),
                [&](obs_canvas_t *canvas) {
        const char *state =
            set(canvas, name, obs_data_get_string(in, "kind"), settings, obs_data_get_bool(in, "use"));
        describe(canvas, out);
        return state;
    });
    obs_data_release(settings);
}

void vertical_transition_remove(obs_data_t *in, obs_data_t *out, void *)
{
    const std::string name = obs_data_get_string(in, "name");
    with_canvas(in, out, !name.empty(), [&](obs_canvas_t *canvas) {
        const Dock d = dock();
        const char *state = d ? remove(d, QString::fromStdString(name)) : "no_list";
        describe(canvas, out);
        return state;
    });
}

void vertical_transition_scene(obs_data_t *in, obs_data_t *out, void *)
{
    const char *uuid = obs_data_get_string(in, "sceneUuid");
    const std::string name = obs_data_get_string(in, "name");
    const long long ms = obs_data_get_int(in, "ms");
    with_canvas(in, out, *uuid && name.size() <= 170 && (!ms || (ms >= 50 && ms <= 20000)), [&](obs_canvas_t *canvas) {
        const char *state = own(canvas, uuid, name, ms);
        describe(canvas, out);
        return state;
    });
}
} // namespace streamerz
#else
namespace streamerz {
// OBS before 31 has no canvases.
static void none(obs_data_t *out)
{
    obs_data_set_string(out, "state", "unsupported");
}
void vertical_transitions(obs_data_t *, obs_data_t *out, void *)
{
    none(out);
}
void vertical_transition_set(obs_data_t *, obs_data_t *out, void *)
{
    none(out);
}
void vertical_transition_remove(obs_data_t *, obs_data_t *out, void *)
{
    none(out);
}
void vertical_transition_scene(obs_data_t *, obs_data_t *out, void *)
{
    none(out);
}
} // namespace streamerz
#endif
