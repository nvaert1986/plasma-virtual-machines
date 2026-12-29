// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QString>
#include <QStringList>

namespace PlasmaVm
{

/// What is wrong with a name and a location for a new VM, for a dialog; empty when both can be used.
/// Why nothing new can be made in the folder @p location, or empty.
[[nodiscard]] QString problemWithLocation(const QString &location);
[[nodiscard]] QString problemWithNewVm(const QString &name, const QString &location, const QStringList &taken);

} // namespace PlasmaVm
