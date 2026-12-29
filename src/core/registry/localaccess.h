// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "util/result.h"

#include <QString>
#include <QStringList>

/// Which things of this computer each VM may have (CFG-36).
///
/// A VM that was copied from elsewhere can name a folder, a file, a disk or a USB device in its settings,
/// and one of its images can say that its content is in another file. The
/// user did not choose that here, so nothing of it is given before the user agreed. What the user adds
/// with this application is agreed by that. The agreement is kept outside the folder of the VM, so that
/// it does not come along with a copy.
namespace PlasmaVm::LocalAccess
{

/// The things in @p config that the user did not agree to yet, as text for the user. What the VM has
/// already, because it runs with @p running, is left out. Reads the headers of the disk images.
[[nodiscard]] QStringList open(const QString &vmFolder, const VmConfig &config, const VmConfig *running = nullptr);

/// Everything of this computer that @p config names, agreed to or not, as text for the user.
[[nodiscard]] QStringList things(const QString &vmFolder, const VmConfig &config);

/// Remembers that the VM may have everything that @p config names.
[[nodiscard]] Status agree(const QString &vmFolder, const VmConfig &config);
/// Remembers what @p after has and @p before did not: the user added it just now. Not the files that
/// an added image refers to, because the user did not see those.
[[nodiscard]] Status agreeToAdded(const QString &vmFolder, const VmConfig &before, const VmConfig &after);

/// The folder of the VM has another name now.
void moved(const QString &from, const QString &to);
/// The VM is gone.
void forget(const QString &vmFolder);

/// The question for the user.
[[nodiscard]] QString question(const QString &vmName, const QStringList &things);

} // namespace PlasmaVm::LocalAccess
