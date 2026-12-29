// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "manage/inventory.h"
#include "util/result.h"
#include "util/taskcontrol.h"

#include <QString>

/// Smaller images, and images in another place (USE-1 to USE-3). For a VM that is off.
namespace PlasmaVm::DiskFiles
{

/// What a disk image is now, for the user.
struct Usage {
    QString file;
    /// As the guest sees it. 0 for an encrypted one without its password, which hides that too.
    qint64 sizeBytes = 0;
    /// On the drive of this computer, without what a linked clone shares with its original.
    qint64 usedBytes = 0;
    bool isLinked = false;
    /// Why it cannot become smaller or move; empty when it can.
    QString compactObstacle;
    QString moveObstacle;
};
[[nodiscard]] Result<Usage> usage(const KnownVm &vm, const DiskConfig &disk);

struct Outcome {
    QString file;
    qint64 usedBefore = 0;
    qint64 usedAfter = 0;
};

/// Makes an image as small as its content. The new one takes the place of the old one only after both
/// were compared. An image of a linked clone gets the content of its original, and no longer needs it.
[[nodiscard]] Result<Outcome> compact(const KnownVm &vm, const QString &diskId, const TaskControl &control = {});

/// Moves an image to @p folder; the folder of the VM itself brings it back there. The old one goes after
/// the VM has the new one, which was compared with it.
[[nodiscard]] Result<Outcome> move(const KnownVm &vm, const QString &diskId, const QString &folder, const TaskControl &control = {});

} // namespace PlasmaVm::DiskFiles
