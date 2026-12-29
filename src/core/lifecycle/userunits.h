// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QString>
#include <QStringList>

/// Unit files in the account of the user, which stay after a restart of the computer.
namespace PlasmaVm::UserUnits
{

[[nodiscard]] QString filePath(const QString &unit);

/// A program with the quoting that systemd reads.
[[nodiscard]] QString quoted(const QString &program);

[[nodiscard]] Status write(const QString &unit, const QString &content);
[[nodiscard]] Status systemctl(const QStringList &arguments);
/// Disables a unit and removes its file. Fine when there is none.
[[nodiscard]] Status remove(const QString &unit);

} // namespace PlasmaVm::UserUnits
