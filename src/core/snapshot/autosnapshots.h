// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "registry/registry.h"
#include "snapshot/snapshotindex.h"
#include "util/result.h"

#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>

/// Snapshots that a VM makes by itself (ASN-1 to ASN-4).
namespace PlasmaVm::AutoSnapshots
{

/// Whether a schedule has a snapshot to make now. @p last is the newest automatic one, or invalid. The first moment
/// of each hour, day or week that this computer is on counts, so one that was missed is done once.
[[nodiscard]] bool isDue(SnapshotSchedule schedule, const QDateTime &last, const QDateTime &now);

/// The automatic snapshots that are too many, oldest first (ASN-2). Not among them: one that the present state comes
/// from, that a snapshot of the user follows on, or where the row of snapshots splits.
[[nodiscard]] QStringList surplus(const SnapshotIndex &index, int keep);

/// Less than a tenth of a drive is free (ASN-4).
[[nodiscard]] bool isTooFull(qint64 freeBytes, qint64 totalBytes);

/// Makes a snapshot and deletes those that are too many. Nothing happens to a VM that is off and did not change since
/// the last one; the result is then false.
[[nodiscard]] Result<bool> make(const KnownVm &vm);

/// For a VM that has one before each start. What goes wrong is told in a notification, and the start goes on.
void beforeStart(const KnownVm &vm);

/// What the timer does: a snapshot of each VM that is due.
void runDue(const QList<KnownVm> &vms, const QDateTime &now);

[[nodiscard]] QString timerName();
[[nodiscard]] QString serviceName();
[[nodiscard]] QString timerContent();
[[nodiscard]] QString serviceContent(const QString &cliBinary);

/// Turns the timer on when a VM needs it, and off when none does (ASN-3). It stays while a VM cannot be read, for
/// example on a drive that is not there now.
[[nodiscard]] Status fitTimer(const QList<KnownVm> &vms);

} // namespace PlasmaVm::AutoSnapshots
