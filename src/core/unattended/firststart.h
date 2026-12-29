// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "unattended/cloudinit.h"
#include "util/result.h"

#include <QString>
#include <QUuid>

namespace PlasmaVm
{

struct KnownVm;

/// The disc that tells cloud-init what to do at the next start, from the moment that it is made until it is taken out
/// again (CIN-1, CIN-2).
///
/// A small program next to QEMU takes it out after some minutes, when the guest has read it. A run that ends earlier,
/// but took long enough to read it, takes it out as well.
namespace FirstStart
{

inline constexpr QLatin1StringView StateFileName("first-start.json");
/// It has the hash of the password in it, so only the user can read it.
inline constexpr QLatin1StringView DiscFileName("first-start.iso");
/// The guest reads the disc in the first seconds.
inline constexpr int ReadSec = 60;
inline constexpr int TakeOutSec = 600;

/// Makes the disc in the folder of a VM and puts it in a drive of its own. @p config is not saved. A disc that is
/// there already is replaced.
[[nodiscard]] Status prepare(const QString &vmFolder, VmConfig &config, const FirstStartData &data);

/// The two steps of it. The disc can also be of another kind, for a system that reads that (APL-2).
[[nodiscard]] Result<QByteArray> discFor(const VmConfig &config, const FirstStartData &data);
[[nodiscard]] Status prepareDisc(const QString &vmFolder, VmConfig &config, const QByteArray &disc);

/// The disc is in the VM.
[[nodiscard]] bool isPending(const QString &vmFolder);
/// An error while it is: what is copied from the VM would have the disc in it.
[[nodiscard]] Status checkTaken(const QString &vmFolder, const QString &vmName);

/// Takes the disc out now and removes it. A VM that is off also loses the drive.
[[nodiscard]] Status takeOut(const KnownVm &vm);

[[nodiscard]] Status startWatcher(const VmConfig &config, const QString &vmFolder);
/// The watcher itself.
int watch(const QUuid &uuid);
/// After the VM ended, while its runtime folder is still there.
void ended(const QString &vmFolder, const QString &runtimeDir);
/// For a VM that is deleted.
void removeFiles(const QString &vmFolder);

} // namespace FirstStart

} // namespace PlasmaVm
