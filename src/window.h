// SPDX-License-Identifier: GPL-2.0-or-later
// OBS's own window, driven from its own thread (window.cpp, vertical.cpp).
#pragma once
#include <obs-module.h>
#include <QObject>
#include <QString>
#include <QWidget>
#include <functional>

class QDialog;

namespace streamerz {
bool is(const QObject *object, const char *name);
QWidget *window();
// Runs on OBS's window thread and waits for it.
void on_window(const std::function<void()> &work);
// Whether it streams or records.
bool on_air();
// One of OBS's own transitions by name, with a reference.
obs_source_t *transition(const char *name);

// Closes the settings OBS opens for a transition it just made.
void close_properties();

// Answers the dialogs one of OBS's own steps opens, before they are drawn.
class Answers : public QObject {
public:
    explicit Answers(QString typed);
    ~Answers() override;

protected:
    bool eventFilter(QObject *object, QEvent *event) override;

private:
    QString name;
    void answer(QDialog *dialog);
};
} // namespace streamerz
