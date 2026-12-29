// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "manage/inventory.h"
#include "util/result.h"

#include <QString>

namespace PlasmaVm::EncryptedDisks
{

/// Whether the password of the present DiskKey::Scope opens the encrypted disks of a VM (STO-14).
/// Also refuses an image that takes content from another file, which nobody could see without the
/// password. A VM without such disks needs none.
///
/// Without a password, or with a wrong one that somebody typed, the user is asked for it
/// (DiskKey::setAsker()). So whatever works with encrypted disks begins with this.
[[nodiscard]] Status check(const QString &vmFolder, const VmConfig &config);
/// Before an encrypted disk is added: the password also has to open what only a snapshot still needs, and
/// the images @p added, which are not in the settings yet.
[[nodiscard]] Status checkForNew(const QString &vmFolder, const VmConfig &config, const QStringList &added = {});
/// Whether the present password opens an image. Never asks, for whoever has the VM locked.
[[nodiscard]] Status open(const QString &absolutePath);
/// The same as check() for one image of the VM.
[[nodiscard]] Status checkImage(const QString &absolutePath, const VmConfig &config);

/// Gives all encrypted disks of a VM that is off another password (STO-15). The present one comes from
/// the DiskKey::Scope. At each moment there is one password that opens all of them, and at the end nothing
/// else does. After an interruption, the same password can be set again to complete it.
///
/// An error means that the present password still counts. Otherwise the new one opens everything, and the
/// answer names what the old one still opens too, which should be nothing. The settings get a new revision,
/// so that another program that is adding a disk with the old password cannot save it.
[[nodiscard]] Result<QStringList> changePassword(const KnownVm &vm, const QString &password);

/// What to tell when changePassword() did not empty every place.
[[nodiscard]] Error oldStillOpens(const QStringList &images);

/// Space on the drive of this computer, which needs no password.
[[nodiscard]] qint64 usedBytes(const QString &absolutePath);

} // namespace PlasmaVm::EncryptedDisks
