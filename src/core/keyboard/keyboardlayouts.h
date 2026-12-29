// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

namespace PlasmaVm
{

/// A keyboard layout as xkeyboard-config names it.
struct KeyboardLayout {
    /// Such as `us`, or `us(intl)` for a variant.
    QString id;
    /// Such as `English (US, intl., with dead keys)`.
    QString name;

    friend bool operator==(const KeyboardLayout &, const KeyboardLayout &) = default;
};

namespace KeyboardLayouts
{

/// All layouts of this computer, sorted by name. Empty when xkeyboard-config is not installed.
[[nodiscard]] QList<KeyboardLayout> all();

/// Reads the list of layouts of xkeyboard-config, which is a file such as `evdev.lst`.
[[nodiscard]] QList<KeyboardLayout> parse(const QByteArray &rules);

/// The first layout in the settings of Plasma, or `us`.
[[nodiscard]] QString ofThisComputer();

/// True for a text that has the form of the id of a layout. Whether there is such a layout is another matter.
[[nodiscard]] bool isId(const QString &id);

} // namespace KeyboardLayouts

} // namespace PlasmaVm
