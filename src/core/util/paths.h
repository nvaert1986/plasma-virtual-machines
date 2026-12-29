// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QString>
#include <QUuid>

namespace PlasmaVm::Paths
{

/// Per-user configuration directory of the application.
[[nodiscard]] QString configDir();

/// Per-user directory for what the application remembers and is no setting.
[[nodiscard]] QString stateDir();
/// Per-user cache directory of the application.
[[nodiscard]] QString cacheDir();

/// The default VM location (`~/VM`).
[[nodiscard]] QString defaultLocation();

/// Base of all runtime directories, or an error when no runtime directory is available.
[[nodiscard]] Result<QString> runtimeBaseDir();

/// Runtime directory of one VM.
[[nodiscard]] Result<QString> runtimeDir(const QUuid &uuid);

/// UUID in the canonical lower-case form without braces.
[[nodiscard]] QString uuidText(const QUuid &uuid);

/// Name of the systemd user unit of a VM.
[[nodiscard]] QString unitName(const QUuid &uuid);
/// The unit of the switch of an internal network (NET-16).
/// The application with the window.
[[nodiscard]] QString applicationBinary();
/// The service that pauses VMs while this computer sleeps.
[[nodiscard]] QString sleepUnitName();
[[nodiscard]] QString networkUnitName(const QString &network);
/// The unit with what a network card needs that was added while the VM ran (PLUG-9).
[[nodiscard]] QString cardUnitName(const QUuid &uuid, const QString &nicId);

/// Prefix of all unit names (overridable so tests never touch real units).
[[nodiscard]] QString unitPrefix();

/// Programs. Each can be overridden through an environment variable, which the tests
/// use to simulate a missing program. An empty result means "not found".
[[nodiscard]] QString qemuBinary();
[[nodiscard]] QString qemuImgBinary();
/// Two parts of QEMU, for looking at the files in an image (BRW-15).
[[nodiscard]] QString nbdBinary();
[[nodiscard]] QString storageDaemonBinary();
[[nodiscard]] QString passtBinary();
[[nodiscard]] QString swtpmBinary();
/// The program that serves shared folders. Each distribution has another place for it.
[[nodiscard]] QString virtiofsdBinary();
[[nodiscard]] QString switchBinary();
/// The program that allows a bridge as root, through pkexec.
[[nodiscard]] QString setupBinary();
[[nodiscard]] QString pkexecBinary();
[[nodiscard]] QString systemctl();
/// The program that shows the screen of a VM over SPICE.
[[nodiscard]] QString remoteViewer();
/// The folder with the memory that VMs share (SHM-1).
[[nodiscard]] QString memoryBlockDir();
/// The device for vsock channels, which is there when the kernel has them.
[[nodiscard]] QString vsockDevice();
/// nmcli, or empty without NetworkManager.
[[nodiscard]] QString networkManagerTool();
/// QEMU's own program that attaches a VM to a bridge. Each distribution has another place for it.
[[nodiscard]] QString bridgeHelper();
[[nodiscard]] QString launcherBinary();
[[nodiscard]] QString cliBinary();

/// Longest path that fits in a unix socket address.
inline constexpr int MaxSocketPathLength = 107;

} // namespace PlasmaVm::Paths
