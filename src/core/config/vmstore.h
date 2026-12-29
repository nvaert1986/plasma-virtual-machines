// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "util/result.h"

#include <QString>

namespace PlasmaVm::VmStore
{

inline constexpr QLatin1StringView ConfigFileName("vm.json");
inline constexpr QLatin1StringView DisksDirName("disks");
inline constexpr QLatin1StringView LogsDirName("logs");
inline constexpr QLatin1StringView TpmDirName("tpm");
inline constexpr QLatin1StringView SnapshotsDirName("snapshots");

/// Path of the configuration file inside a VM folder.
[[nodiscard]] QString configPath(const QString &folder);

/// Reads and validates the configuration of the VM in @p folder.
[[nodiscard]] Result<VmConfig> load(const QString &folder);

/// Creates the folder of a new VM with its sub-folders and writes the configuration.
/// Fails when the folder already holds a VM.
[[nodiscard]] Status create(const QString &folder, const VmConfig &config);

/// Saves a changed configuration (CFG-10, CFG-11).
///
/// @p config must carry the revision it was loaded with. Under the folder lock the
/// revision on disk is compared with it; when they differ another program changed the
/// VM in between and the save fails. On success the revision in @p config is advanced.
[[nodiscard]] Status save(const QString &folder, VmConfig &config);

/// As save(), for a caller that holds the lock of the folder.
[[nodiscard]] Status saveLocked(const QString &folder, VmConfig &config);

/// Keeps a configuration file of an older format once as `vm.json.v<N>.bak` (CFG-7). save()
/// does this itself.
[[nodiscard]] Status keepOldFormat(const QString &folder);

/// Turns a path stored in the configuration into an absolute one.
[[nodiscard]] QString resolvePath(const QString &folder, const QString &storedPath);

/// Inverse of resolvePath(): a path inside the VM folder becomes relative to it.
[[nodiscard]] QString storablePath(const QString &folder, const QString &absolutePath);

/// True when @p absolutePath lies inside @p folder.
[[nodiscard]] bool isInsideFolder(const QString &folder, const QString &absolutePath);

/// True when the file may be deleted along with the VM: it is inside @p folder, also
/// after following symbolic links in its directory.
[[nodiscard]] bool mayDelete(const QString &folder, const QString &absolutePath);

} // namespace PlasmaVm::VmStore
