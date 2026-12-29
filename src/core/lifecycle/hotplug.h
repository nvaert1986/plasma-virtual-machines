// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "lifecycle/runningconfig.h"
#include "registry/registry.h"
#include "util/result.h"

#include <QList>
#include <QString>
#include <QStringList>

namespace PlasmaVm
{

class QmpClient;

/// What became of the changes for a running VM (PLUG-1).
struct HotplugReport {
    /// What the guest has now, in words.
    QStringList applied;
    /// What waits for the next start, and why.
    QStringList waiting;
};

namespace Hotplug
{

/// One step from the running hardware to the wanted hardware.
struct Step {
    enum class Kind {
        RemoveDisk,
        RemoveNic,
        AddController,
        AddDisk,
        SetLimits,
        AddNic,
        SetCable,
        SetPort,
        SetProcessors,
        AddMemory,
        RemoveFolder,
        AddFolder,
    };
    Kind kind = Kind::RemoveDisk;
    /// Identifier of the disk, card or shared folder.
    QString id;

    friend bool operator==(const Step &, const Step &) = default;
};

struct Plan {
    QList<Step> steps;
    /// Differences that cannot be applied, and why.
    QStringList waiting;
};

/// What can be done now to get from @p running to @p wanted. A pure function.
[[nodiscard]] Plan plan(const RunningConfig &running, const VmConfig &wanted);

/// Takes out of @p running what the guest released after its time was over, and closes what belongs
/// to it. The caller holds the control connection.
void finishRemovals(QmpClient &client, RunningConfig &running, const QString &runtimeDir);

/// The memory modules that bring the running VM to @p sizeMiB, spread over its NUMA nodes.
[[nodiscard]] QList<MemoryModule> modulesFor(const RunningConfig &running, qint64 sizeMiB);

/// Applies the saved configuration of @p vm to the running VM as far as that is possible. A VM that
/// is not running is no error: the report is empty then.
[[nodiscard]] Result<HotplugReport> apply(const KnownVm &vm);

} // namespace Hotplug

} // namespace PlasmaVm
