// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QHash>
#include <QList>
#include <QString>

namespace PlasmaVm
{

/// One key, with the keys that are held down meanwhile. Linux key codes.
struct KeyPress {
    uint key = 0;
    bool shift = false;
    /// The right Alt key, which many layouts call AltGr.
    bool altGr = false;

    friend bool operator==(const KeyPress &, const KeyPress &) = default;
};

/// Makes key presses of a text, for a guest with a certain keyboard layout (KEY-1, KEY-2).
///
/// The guest makes letters of keys by its own layout, so the same text needs other keys there. This turns
/// the layout around: for each character the keys that make it.
class TextTyper
{
public:
    /// For a layout of KeyboardLayouts.
    [[nodiscard]] static Result<TextTyper> forLayout(const QString &layoutId);

    struct Keys {
        QList<KeyPress> presses;
        /// The characters of the text that this layout cannot make, each once (KEY-3).
        QStringList missing;
    };
    /// A line break becomes Enter and a tab the Tab key.
    [[nodiscard]] Keys keysFor(const QString &text) const;

private:
    QHash<char32_t, QList<KeyPress>> m_characters;
};

} // namespace PlasmaVm
