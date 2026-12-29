// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QList>
#include <QString>

#include <utility>

namespace PlasmaVm::TestSupport
{

/// Splits an option string the way QEMU does: a single comma separates `key=value`
/// pairs, a doubled comma is a literal comma inside a value, and the key ends at the
/// first equals sign. Written independently of the escaping code under test, so the two
/// can be checked against each other.
[[nodiscard]] inline QList<std::pair<QString, QString>> splitLikeQemu(const QString &option)
{
    QList<std::pair<QString, QString>> parts;
    QString current;
    const auto flush = [&parts, &current] {
        const qsizetype equals = current.indexOf(QLatin1Char('='));
        if (equals < 0) {
            parts.append({current, QString()});
        } else {
            parts.append({current.left(equals), current.mid(equals + 1)});
        }
        current.clear();
    };
    for (qsizetype i = 0; i < option.size(); ++i) {
        const QChar c = option.at(i);
        if (c != QLatin1Char(',')) {
            current.append(c);
        } else if (i + 1 < option.size() && option.at(i + 1) == QLatin1Char(',')) {
            current.append(c);
            ++i;
        } else {
            flush();
        }
    }
    flush();
    return parts;
}

} // namespace PlasmaVm::TestSupport
