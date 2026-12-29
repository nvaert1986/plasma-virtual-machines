// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QString>
#include <QStringList>

namespace PlasmaVm
{
struct VmConfig;

/// A start of which nothing is kept (THR-1). The images of the VM are only read; everything the guest
/// writes goes into a folder that is removed when the VM stops.
namespace Throwaway
{

/// Makes the folder for a start: an empty image for each disk that the guest can write, and copies of the
/// UEFI variables and the TPM. What a crash left behind is removed first. Needs a DiskKey::Scope when a
/// disk is encrypted, because its layer is encrypted too.
[[nodiscard]] Status prepare(const QString &vmFolder, const VmConfig &config);

/// Removes the folder with everything in it (THR-2). Fine when there is none.
[[nodiscard]] Status remove(const QString &vmFolder);

/// Whether the VM with this runtime directory was started this way.
[[nodiscard]] bool isActive(const QString &runtimeDir);
[[nodiscard]] Status markActive(const QString &runtimeDir);

/// Fails with the reason when the VM runs this way, for what cannot be done then (THR-3).
[[nodiscard]] Status checkKept(const VmConfig &config);

/// What the guest can still change for good, in words for the user: whole disks, floppy disks and shared folders (THR-4).
[[nodiscard]] QStringList unprotected(const VmConfig &config);
/// That as a text to show before the start.
[[nodiscard]] QString question(const QString &vmName, const QStringList &things);

} // namespace Throwaway

} // namespace PlasmaVm
