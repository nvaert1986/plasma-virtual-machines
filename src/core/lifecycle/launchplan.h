// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "qemu/commandline.h"
#include "util/result.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>
#include <QUuid>

namespace PlasmaVm
{

/// Exactly what one start of a VM runs: helper programs first, then QEMU (LIFE-2).
///
/// Written into the runtime directory by the start sequence and executed by the
/// launcher inside the unit. It stays there while the VM runs; comparing it with a
/// freshly generated plan tells whether configuration changes are pending (LIFE-14).
struct LaunchPlan {
    static constexpr int PlanVersion = 1;

    QUuid vmUuid;
    QString vmFolder;
    int shutdownTimeoutSec = 90;
    QList<HelperCommand> helpers;
    /// Places on bridges that the launcher opens for QEMU, and the program that does it (NET-10).
    QString bridgeHelper = {};
    QList<BridgePort> bridgePorts = {};
    /// Whole disks that the launcher opens for QEMU, after UDisks asked for the password (PHY-5).
    QList<PhysicalDiskFile> physicalDisks = {};
    /// Cards that the launcher asks an administrator for, and how much memory QEMU may lock then (CARD-6, CARD-10).
    QList<CardRequest> cards = {};
    qint64 lockedMiB = 0;
    /// QEMU gets the standard input of the launcher under this number, which is the password of the
    /// encrypted disks (STO-12). -1 without such disks.
    int diskKeyFd = -1;
    /// What PipeWire tells others about the sound of the VM, for PIPEWIRE_PROPS. Empty without sound (SND-5).
    QString streamProperties = {};
    QString qemuProgram;
    QStringList qemuArguments;

    friend bool operator==(const LaunchPlan &, const LaunchPlan &) = default;

    [[nodiscard]] QByteArray toJson() const;
    [[nodiscard]] static Result<LaunchPlan> fromJson(const QByteArray &data);

    /// Path of the plan file inside a runtime directory.
    [[nodiscard]] static QString filePath(const QString &runtimeDir);

    /// Reads the plan of a running VM.
    [[nodiscard]] static Result<LaunchPlan> load(const QString &runtimeDir);
};

/// Largest plan file that is accepted.
inline constexpr qint64 MaxPlanBytes = 4LL * 1024 * 1024;

} // namespace PlasmaVm
