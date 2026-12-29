// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "registry/registry.h"
#include "util/result.h"

#include <QString>

namespace PlasmaVm::Autostart
{

/// Name and location of the user unit that runs `plasma-vm autostart run` (LIFE-13).
[[nodiscard]] QString unitName();
[[nodiscard]] QString unitFilePath();

/// Content of that unit file.
[[nodiscard]] QString unitFileContent(const QString &cliBinary);

/// The VMs of @p vms that start at login, in the order they do so: by their number, and those
/// without one after that (LIFE-15).
[[nodiscard]] QList<KnownVm> startSequence(const QList<KnownVm> &vms);

/// Writes the unit file and enables it.
[[nodiscard]] Status enable();

/// Disables the unit and removes the file.
[[nodiscard]] Status disable();

/// True when the unit is enabled.
[[nodiscard]] bool isEnabled();

} // namespace PlasmaVm::Autostart
