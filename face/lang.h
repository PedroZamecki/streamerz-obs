// SPDX-License-Identifier: GPL-2.0-or-later
// OBS locale callbacks backed by the .ini files compiled into the single-file add-on.
#pragma once
#include "messages.h"
#include <QString>

static bool portuguese;

void obs_module_set_locale(const char *locale)
{
    portuguese = locale && !strncmp(locale, "pt", 2);
}

bool obs_module_get_string(const char *key, const char **value)
{
    for (auto &entry : face::messages)
        if (!strcmp(entry.key, key)) {
            *value = portuguese ? entry.pt : entry.en;
            return true;
        }
    return false;
}

const char *obs_module_text(const char *key)
{
    const char *value = key;
    obs_module_get_string(key, &value);
    return value;
}

namespace face
{
static QString label(const char *key)
{
    return QString::fromUtf8(obs_module_text(key));
}

// Reasons are written in English for the requests. The same words are in the locale files for people.
static QString explained(const std::string &why)
{
    auto text = QString::fromStdString(why);
    for (auto &entry : messages) {
        if (strncmp(entry.key, "why_", 4))
            continue;
        auto en = QString::fromUtf8(entry.en), said = QString::fromUtf8(portuguese ? entry.pt : entry.en);
        if (text == en)
            return said;
        if (en.endsWith("%1") && text.startsWith(en.chopped(2)))
            return said.arg(text.mid(en.size() - 2));
    }
    // "line 3: a comma is missing", or the folder of a design.
    auto at = text.indexOf(": ");
    if (at < 0)
        return text;
    auto where = text.left(at);
    if (where.startsWith("line "))
        where = label("Line").arg(where.mid(5));
    return where + ": " + explained(text.mid(at + 2).toStdString());
}
} // namespace face
