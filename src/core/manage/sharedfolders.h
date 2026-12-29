// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "manage/inventory.h"

#include <QString>
#include <QStringList>

/// What the window and the command line tool say about shared folders (SHR-7, SHR-8).
namespace PlasmaVm::SharedFolders
{

/// A name for the guest that comes from the name of the folder and is not in use yet.
[[nodiscard]] QString suggestedName(const QString &path, const QList<SharedFolderConfig> &present);

/// What to ask before a folder is shared that holds more than the user may think, and otherwise an empty
/// text (SHR-8). @p locations are the folders with virtual machines.
[[nodiscard]] QString question(const QString &path, const Inventory &inventory);

/// The command that mounts the folder in Linux, for now.
[[nodiscard]] QString mountCommand(const SharedFolderConfig &folder);
/// The line for /etc/fstab in Linux, for every start.
[[nodiscard]] QString fstabLine(const SharedFolderConfig &folder);
/// What Windows needs for it, in words.
[[nodiscard]] QString windowsText(const SharedFolderConfig &folder);

} // namespace PlasmaVm::SharedFolders
