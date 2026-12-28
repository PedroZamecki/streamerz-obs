// SPDX-License-Identifier: GPL-2.0-or-later
// A dock shell lives with OBS. Only the open dock owns sources (weakly), controls and pictures.
#pragma once
#include "thumbnails.h"
#include <QApplication>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QFileDialog>
#include <QFormLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QUrl>
#include <QTextDocument>
#include <functional>

namespace face
{
enum Role { Key = Qt::UserRole, Shot, Worn, RemoveKey };

class CardPainter final : public QStyledItemDelegate
{
  public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        // Qt also paints the ones a search or the other tab hides, with an empty place.
        if (option.rect.width() < 40)
            return;
        p->save();
        p->setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        QRect box = option.rect.adjusted(4, 4, -4, -4);
        bool active = index.data(Worn).toBool();
        bool hover = option.state & (QStyle::State_MouseOver | QStyle::State_HasFocus);
        auto accent = option.palette.highlight().color();
        p->setBrush(active ? accent : option.palette.button().color());
        p->setPen(hover ? QPen(option.palette.text().color(), 2) : QPen(Qt::NoPen));
        p->drawRoundedRect(box, 9, 9);
        int side = box.width() - 8;
        auto picture = QRect(box.left() + 4, box.top() + 4, side, side);
        QPainterPath path;
        path.addRoundedRect(picture, 6, 6);
        p->save();
        p->setClipPath(path);
        p->drawPixmap(picture, index.data(Qt::DecorationRole).value<QPixmap>());
        p->restore();
        if (active || index.data(Key).toString().startsWith("obs_")) {
            auto name = label(!active ? "Mine" : index.data(Shot).toBool() ? "Playing" : "On");
            auto badge = QRect(picture.topLeft() + QPoint(4, 4), QSize(option.fontMetrics.horizontalAdvance(name) + 14, 23));
            p->setBrush(active ? accent : QColor(27, 31, 42, 225));
            p->setPen(Qt::NoPen);
            p->drawRoundedRect(badge, 6, 6);
            p->setPen(active ? option.palette.highlightedText().color() : QColor(Qt::white));
            p->drawText(badge, Qt::AlignCenter, name);
        }
        auto caption = box.adjusted(4, side + 5, -4, -2);
        p->setPen(active ? option.palette.highlightedText().color() : option.palette.text().color());
        p->drawText(caption, Qt::AlignCenter, option.fontMetrics.elidedText(index.data().toString(), Qt::ElideRight, caption.width()));
        p->restore();
    }
};

class Tiles final : public QListWidget
{
  public:
    Tiles()
    {
        setViewMode(IconMode);
        setMovement(Static);
        setResizeMode(Adjust);
        setSelectionMode(NoSelection);
        setVerticalScrollMode(ScrollPerPixel);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setMouseTracking(true);
        setFrameShape(QFrame::NoFrame);
        setItemDelegate(new CardPainter(this));
        setCursor(Qt::PointingHandCursor);
        setSpacing(0);
    }
    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Space) {
            if (currentItem() && !currentItem()->isHidden() && !event->isAutoRepeat())
                itemClicked(currentItem());
            return;
        }
        QListWidget::keyPressEvent(event);
    }
    void resizeEvent(QResizeEvent *event) override
    {
        QListWidget::resizeEvent(event);
        // What Qt keeps free for the scroll bar is not for tiles.
        int available = std::max(1, maximumViewportSize().width() - style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, this) - 1);
        int side = available / std::max(1, available / 108);
        setGridSize({side, side + 26});
    }
};

class Panel;
static QPointer<Panel> panel;
static std::atomic<bool> visible{false};

static QWidget *main_window()
{
    return static_cast<QWidget *>(obs_frontend_get_main_window());
}

// A name is a name: in a menu "&" would underline a letter.
static QString plain(QString name)
{
    return name.replace('&', "&&");
}

// Never run file work or a preview in an event handler. The completion is delivered on the UI thread.
static void background(std::function<void()> work)
{
    using Task = std::function<void()>;
    obs_queue_task(OBS_TASK_DESTROY, [](void *p) {
        std::unique_ptr<Task> task(static_cast<Task *>(p));
        (*task)();
    }, new Task(std::move(work)), false);
}

class Panel final : public QWidget
{
    QComboBox *sources = new QComboBox;
    // Buttons, not tabs: OBS draws the other tab so faint that it reads as off.
    QPushButton *looksTab = new QPushButton(label("Looks")), *effectsTab = new QPushButton(label("Effects"));
    QLineEdit *search = new QLineEdit;
    Tiles *tiles = new Tiles;
    QPushButton *layers = new QPushButton, *clear = new QPushButton(label("TakeOff")), *stop = new QPushButton(label("Halt"));
    QPushButton *add = new QPushButton(label("Import")), *mine = new QPushButton(label("Manage"));
    QLabel *hint = new QLabel, *notice = new QLabel;
    QMenu *worn = new QMenu(this), *personalMenu = new QMenu(this);
    QTimer expiry;
    // A camera without the filters is offered too: its first look adds them.
    struct Target {
        Weak parent, filter;
    };
    std::vector<Target> targets;
    Library own;
    unsigned revision = 0;
    QString problem;
    bool working = false;
    static constexpr const char *changes[] = {"source_create", "source_remove", "source_rename"};
    static void changed(void *, calldata_t *) { refresh_gallery(); }

    static bool same(const Weak &a, const Weak &b) { return a.get() == b.get(); }

    template <class Use> static void with(const Weak &weak, Use use)
    {
        if (auto source = weak ? obs_weak_source_get_source(weak.get()) : nullptr) {
            use(source);
            obs_source_release(source);
        }
    }

    template <class Use> void current(Use use)
    {
        auto index = size_t(sources->currentIndex());
        if (index < targets.size())
            with(targets[index].filter, [&](obs_source_t *source) {
                if (auto f = static_cast<Filter *>(obs_obj_get_data(source)))
                    use(*f);
            });
    }

    void apply(const std::string &command)
    {
        if (!working)
            problem.clear();
        bool starts = command.rfind("play.", 0) == 0 || command.rfind("wear.", 0) == 0;
        auto index = size_t(sources->currentIndex());
        if (starts && index < targets.size() && !targets[index].filter)
            with(targets[index].parent, [&](obs_source_t *source) {
                auto filter = obs_source_create_private(id, obs_module_text("Title"), nullptr);
                if (!filter)
                    return;
                obs_source_filter_add(source, filter);
                targets[index].filter.reset(obs_source_get_weak_source(filter), obs_weak_source_release);
                obs_source_release(filter);
            });
        current([&](Filter &f) {
            if (starts && !obs_source_enabled(f.self))
                obs_source_set_enabled(f.self, true);
            if (command.rfind("play.obs_", 0) == 0) {
                auto settings = obs_source_get_settings(f.self);
                obs_data_set_string(settings, "lastEffect", command.c_str() + 5);
                obs_data_release(settings);
                obs_frontend_save();
            }
            change(f, command.c_str());
        });
    }

    void choose(QListWidgetItem *item)
    {
        if (!item)
            return;
        if (item->data(Shot).toBool())
            apply("play." + item->data(Key).toString().toStdString());
        else if (item->data(Worn).toBool())
            apply("remove." + item->data(RemoveKey).toString().toStdString());
        else
            apply("wear." + item->data(Key).toString().toStdString());
    }

    void narrow()
    {
        int count = 0;
        bool shots = effectsTab->isChecked();
        for (int i = 0; i < tiles->count(); ++i) {
            auto item = tiles->item(i);
            bool match = shots == item->data(Shot).toBool() &&
                         (item->text().contains(search->text(), Qt::CaseInsensitive) ||
                          item->data(Key).toString().contains(search->text(), Qt::CaseInsensitive));
            item->setHidden(!match);
            count += match;
        }
        tiles->setCurrentItem(nullptr);
        hint->setText(label(!count ? "Missing" : shots ? "PlayHint" : "Wear"));
        tiles->scrollToTop();
    }

    void rebuild()
    {
        tiles->clear();
        personalMenu->clear();
        auto append = [&](const std::string &key, QString name, bool shot, const QPixmap &picture) {
            auto item = new QListWidgetItem(name, tiles);
            item->setData(Key, QString::fromStdString(key));
            item->setData(Shot, shot);
            item->setData(Qt::DecorationRole, picture);
            item->setToolTip(Qt::convertFromPlainText(name + "\n" + QString::fromStdString(key)));
        };
        for (auto &entry : own.items) {
            auto name = QString::fromStdString(entry.name);
            append(entry.key, name, entry.effect, QPixmap::fromImage(entry.image));
            personalMenu->addAction(plain(name), this, [this, key = entry.key, name] { discard(key, name); });
        }
        for (auto &key : own.broken)
            if (personal(key)) {
                auto name = label("Damaged").arg(QString::fromStdString(key));
                personalMenu->addAction(name, this, [this, key, name] { discard(key, name); });
            }
        mine->setVisible(!personalMenu->isEmpty());
        auto sheet = QImage::fromData(thumbnails, int(sizeof thumbnails), "PNG");
        int i = 0;
        auto built = [&](const Drawn &entry, bool shot) {
            auto image = sheet.copy(i % 8 * tile, i / 8 * tile, tile, tile);
            append(entry.id, label(entry.id), shot, QPixmap::fromImage(image));
            ++i;
        };
        for (auto &entry : looks)
            built(entry, false);
        for (auto &entry : effects)
            built(entry, true);
        narrow();
        update_state();
    }

    void edit(std::function<bool()> work)
    {
        if (working)
            return;
        working = true;
        add->setEnabled(false);
        mine->setEnabled(false);
        problem = label("Busy");
        update_state();
        background([self = QPointer<Panel>(this), work = std::move(work)] {
            QString error;
            bool shot = false;
            try {
                shot = work();
            } catch (const std::exception &e) {
                error = QString::fromUtf8(e.what());
            }
            QMetaObject::invokeMethod(qApp, [self, error, shot] {
                if (!self)
                    return;
                self->working = false;
                self->add->setEnabled(true);
                self->mine->setEnabled(true);
                self->problem.clear();
                if (error.isEmpty()) {
                    (shot ? self->effectsTab : self->looksTab)->setChecked(true);
                    self->search->clear();
                    self->reload();
                } else {
                    self->problem = label("Problem").arg(explained(error.toStdString()));
                    self->update_state();
                }
            }, Qt::QueuedConnection);
        });
    }

    void discard(std::string key, const QString &name)
    {
        bool used = false;
        for (auto &target : targets)
            with(target.filter, [&](obs_source_t *source) {
                if (auto f = static_cast<Filter *>(obs_obj_get_data(source))) {
                    std::lock_guard guard(f->lock);
                    for (auto &layer : f->wanted.layers)
                        used |= !layer.end && layer.look->id == key;
                }
            });
        if (used) {
            problem = label("InUse").arg(name);
            update_state();
            return;
        }
        // The dock may close behind a question, and this panel with it.
        QPointer<Panel> self(this);
        QMessageBox ask(QMessageBox::Question, label("Remove"), label("Confirm").arg(name), QMessageBox::NoButton, main_window());
        ask.setTextFormat(Qt::PlainText);
        auto yes = ask.addButton(label("Manage"), QMessageBox::AcceptRole);
        ask.setDefaultButton(ask.addButton(label("Cancel"), QMessageBox::RejectRole));
        ask.exec();
        if (ask.clickedButton() != yes || !self)
            return;
        edit([key] {
            bool effect = false;
            for (auto &entry : imported().items)
                effect |= entry.key == key && entry.effect;
            remove_design(key);
            emit("", "gallery");
            return effect;
        });
    }

    void import_file()
    {
        QPointer<Panel> self(this);
        auto file = QFileDialog::getOpenFileName(main_window(), label("New"), {}, label("File"));
        if (file.isEmpty() || !self)
            return;
        bool model = file.endsWith(".glb", Qt::CaseInsensitive);
        QDialog dialog(main_window());
        dialog.setWindowTitle(label("New"));
        auto form = new QFormLayout(&dialog);
        auto name = new QLineEdit(QFileInfo(file).completeBaseName());
        name->setMaxLength(48);
        name->selectAll();
        form->addRow(label("Name"), name);
        QComboBox anchor;
        if (model) {
            for (auto place : {"eyes", "forehead", "nose", "mouth", "chin", "ear", "cheek"})
                anchor.addItem(label(place), place);
            form->addRow(label("Anchor"), &anchor);
        }
        auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        form->addRow(buttons);
        auto ok = buttons->button(QDialogButtonBox::Ok);
        ok->setText(label("Import"));
        buttons->button(QDialogButtonBox::Cancel)->setText(label("Cancel"));
        QObject::connect(name, &QLineEdit::textChanged, ok, [ok](const QString &text) { ok->setEnabled(!text.simplified().isEmpty()); });
        if (dialog.exec() != QDialog::Accepted || !self)
            return;
        edit([title = name->text(), file = file.toStdString(), model, on = anchor.currentData().toString().toStdString()] {
            bool effect = save_design(title, {}, model ? "" : file, model ? file : "", on).effect;
            emit("", "gallery");
            return effect;
        });
    }

  public:
    Panel()
    {
        auto layout = new QVBoxLayout(this);
        layout->setContentsMargins(10, 8, 10, 8);
        sources->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        sources->setAccessibleName(label("Source"));
        layout->addWidget(sources);
        auto controls = new QHBoxLayout;
        layers->setMenu(worn);
        controls->addWidget(layers);
        controls->addWidget(clear);
        controls->addWidget(stop);
        controls->addStretch();
        clear->setToolTip(label("Clear"));
        stop->setToolTip(label("Stop"));
        layout->addLayout(controls);
        auto browse = new QHBoxLayout;
        search->setPlaceholderText(label("Search"));
        search->setClearButtonEnabled(true);
        for (auto tab : {looksTab, effectsTab}) {
            tab->setCheckable(true);
            tab->setAutoExclusive(true);
            browse->addWidget(tab);
        }
        looksTab->setChecked(true);
        browse->addWidget(search, 1);
        layout->addLayout(browse);
        for (auto line : {notice, hint}) {
            line->setTextFormat(Qt::PlainText);
            line->setWordWrap(true);
            layout->addWidget(line);
        }
        layout->addWidget(tiles, 1);
        auto tools = new QHBoxLayout;
        auto folder = new QPushButton(label("Files"));
        folder->setToolTip(label("Folder"));
        mine->setMenu(personalMenu);
        add->setToolTip(label("Hint"));
        tools->addWidget(add);
        tools->addWidget(mine);
        tools->addStretch();
        tools->addWidget(folder);
        layout->addLayout(tools);
        expiry.setSingleShot(true);
        QObject::connect(&expiry, &QTimer::timeout, this, &Panel::update_state);
        QObject::connect(tiles, &QListWidget::itemClicked, this, &Panel::choose);
        QObject::connect(sources, &QComboBox::currentIndexChanged, this, &Panel::update_state);
        QObject::connect(effectsTab, &QPushButton::toggled, this, &Panel::narrow);
        QObject::connect(search, &QLineEdit::textChanged, this, &Panel::narrow);
        QObject::connect(clear, &QPushButton::clicked, this, [this] { apply("clear"); });
        QObject::connect(stop, &QPushButton::clicked, this, [this] { apply("stop"); });
        QObject::connect(add, &QPushButton::clicked, this, &Panel::import_file);
        QObject::connect(folder, &QPushButton::clicked, this, [this] {
            auto path = library();
            if (path.isEmpty() || !QDir().mkpath(path) || !QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
                QMessageBox::warning(main_window(), label("Gallery"), label("NoFolder"));
        });
        tiles->setContextMenuPolicy(Qt::CustomContextMenu);
        QObject::connect(tiles, &QWidget::customContextMenuRequested, this, [this](QPoint point) {
            auto item = tiles->itemAt(point);
            if (!item)
                return;
            auto key = item->data(Key).toString().toStdString();
            if (!personal(key))
                return;
            auto name = item->text();
            QPointer<Panel> self(this);
            QMenu menu;
            menu.addAction(label("Remove"));
            if (menu.exec(tiles->viewport()->mapToGlobal(point)) && self)
                discard(key, name);
        });
        // OBS's theme draws this one as a warning.
        notice->setProperty("class", "text-warning");
        notice->setProperty("themeID", "warning");
        for (auto signal : changes)
            signal_handler_connect(obs_get_signal_handler(), signal, changed, nullptr);
        select_source();
        reload();
    }
    ~Panel() override
    {
        for (auto signal : changes)
            signal_handler_disconnect(obs_get_signal_handler(), signal, changed, nullptr);
    }

    void reload()
    {
        background([self = QPointer<Panel>(this), serial = ++revision] {
            auto saved = imported(true);
            QMetaObject::invokeMethod(qApp, [self, serial, saved = std::move(saved)]() mutable {
                if (self && self->revision == serial) {
                    self->own = std::move(saved);
                    self->rebuild();
                }
            }, Qt::QueuedConnection);
        });
    }

    void select_source(obs_source_t *preferred = nullptr)
    {
        Target selected;
        if (auto index = size_t(sources->currentIndex()); index < targets.size())
            selected = targets[index];
        std::vector<std::pair<QString, Target>> found, bare;
        auto lists = std::make_pair(&found, &bare);
        obs_enum_sources([](void *context, obs_source_t *parent) {
            auto &out = *static_cast<decltype(lists) *>(context);
            auto before = out.first->size();
            obs_source_enum_filters(parent, [](obs_source_t *source, obs_source_t *child, void *data) {
                if (strcmp(obs_source_get_id(child), id))
                    return;
                auto name = QString::fromUtf8(obs_source_get_name(source));
                auto own = obs_source_get_name(child);
                if (strcmp(own, title) && strcmp(own, obs_module_text("Title")))
                    name += " / " + QString::fromUtf8(own);
                static_cast<decltype(found) *>(data)->push_back({name, {weak(source), weak(child)}});
            }, out.first);
            if (out.first->size() == before && camera(parent) && !obs_source_removed(parent))
                out.second->push_back({QString::fromUtf8(obs_source_get_name(parent)), {weak(parent), nullptr}});
            return true;
        }, &lists);
        found.insert(found.end(), bare.begin(), bare.end());
        QSignalBlocker block(sources);
        sources->clear();
        targets.clear();
        int at = -1;
        for (auto &[name, target] : found) {
            int row = int(targets.size());
            if (preferred && target.filter && obs_weak_source_references_source(target.filter.get(), preferred))
                at = row;
            else if (!preferred && selected.parent && same(target.parent, selected.parent) && (at < 0 || same(target.filter, selected.filter)))
                at = row;
            sources->addItem(name);
            targets.push_back(std::move(target));
        }
        if (!targets.empty())
            sources->setCurrentIndex(std::max(at, 0));
        update_state();
    }

    static Weak weak(obs_source_t *source) { return {obs_source_get_weak_source(source), obs_weak_source_release}; }

    void update_state()
    {
        std::vector<Layer> all;
        QString message = problem;
        if (message.isEmpty() && !own.error.empty())
            message = label("Broken").arg(explained(own.error));
        bool available = !targets.empty();
        current([&](Filter &f) {
            std::lock_guard guard(f.lock);
            if (message.isEmpty() && !obs_source_enabled(f.self))
                message = label("Off");
            all = f.wanted.layers;
            if (message.isEmpty() && !f.error.empty())
                message = label("Problem").arg(explained(f.error));
        });
        if (!available && message.isEmpty())
            message = label("Pick");
        notice->setText(message);
        notice->setVisible(!message.isEmpty());
        tiles->setEnabled(available);
        expiry.stop();
        worn->clear();
        uint64_t now = clock_ns(), next = 0;
        bool playing = false;
        for (int i = 0; i < tiles->count(); ++i)
            tiles->item(i)->setData(Worn, false);
        for (auto &layer : all) {
            if (layer.end && now >= layer.end)
                continue;
            if (layer.end && (!next || layer.end < next))
                next = layer.end;
            auto name = QString::fromStdString(layer.key);
            auto key = QString::fromStdString(layer.look->id);
            for (int i = 0; i < tiles->count(); ++i) {
                auto item = tiles->item(i);
                if (item->data(Key).toString() == key) {
                    item->setData(Worn, true);
                    item->setData(RemoveKey, QString::fromStdString(layer.key));
                    name = item->text();
                }
            }
            if (layer.started)
                playing = true;
            else
                worn->addAction(label("Action").arg(plain(name)), this, [this, key = layer.key] { apply("remove." + key); });
        }
        if (next)
            expiry.start(int((next - now + 999999) / 1000000));
        layers->setText(label("Active").arg(worn->actions().size()));
        layers->setEnabled(!worn->isEmpty());
        clear->setEnabled(!worn->isEmpty());
        stop->setEnabled(playing);
    }
};

static void refresh_gallery(bool reload)
{
    // Loading a scene collection says this for each source: once is enough.
    static std::atomic<bool> waiting{false}, whole{false};
    if (!visible.load())
        return;
    if (reload)
        whole = true;
    if (waiting.exchange(true))
        return;
    QMetaObject::invokeMethod(qApp, [] {
        waiting = false;
        bool all = whole.exchange(false);
        if (!panel)
            return;
        panel->select_source();
        if (all)
            panel->reload();
    }, Qt::QueuedConnection);
}

class GalleryDock final : public QWidget
{
  public:
    GalleryDock()
    {
        auto box = new QVBoxLayout(this);
        box->setContentsMargins(0, 0, 0, 0);
    }
    QSize sizeHint() const override { return {520, 660}; }
    void showEvent(QShowEvent *) override
    {
        if (!panel) {
            panel = new Panel;
            layout()->addWidget(panel);
            visible = true;
        }
    }
    void hideEvent(QHideEvent *event) override
    {
        // Minimized with OBS is not closed: the search and the place in the list stay.
        if (event->spontaneous())
            return;
        visible = false;
        if (panel) {
            layout()->removeWidget(panel);
            panel->hide();
            panel->deleteLater();
            panel = nullptr;
        }
    }
};

static QPointer<GalleryDock> dock;

static void open_gallery(obs_source_t *source)
{
    if (!dock)
        return;
    auto window = dock->parentWidget();
    if (window) {
        window->show();
        window->raise();
        window->activateWindow();
        if (panel)
            panel->select_source(source);
    }
}

// OBS closes: nothing may be left waiting for a module that is gone.
static void leaving(enum obs_frontend_event event, void *)
{
    if (event != OBS_FRONTEND_EVENT_EXIT)
        return;
    visible = false;
    delete panel;
}

static void close_gallery()
{
    visible = false;
    obs_frontend_remove_event_callback(leaving, nullptr);
}

static void register_gallery()
{
    dock = new GalleryDock;
    if (obs_frontend_add_dock_by_id("streamerz-face-gallery", obs_module_text("Gallery"), dock))
        obs_frontend_add_event_callback(leaving, nullptr);
    else
        delete dock;
}
} // namespace face
