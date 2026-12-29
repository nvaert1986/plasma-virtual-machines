// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "registry/registry.h"
#include "snapshot/snapshotindex.h"
#include "util/result.h"

#include <QList>
#include <QString>
#include <QStringList>

namespace PlasmaVm::Snapshots
{

/// The folder with the snapshots of a VM.
[[nodiscard]] QString folder(const QString &vmFolder);
/// The picture of the screen of a snapshot. The file may be absent.
[[nodiscard]] QString pictureFile(const QString &vmFolder, const QString &id);

/// The file with the list of them.
[[nodiscard]] QString indexPath(const QString &vmFolder);

/// The snapshots of a VM. A VM without any gives an empty index.
[[nodiscard]] Result<SnapshotIndex> list(const QString &vmFolder);

/// The name of a snapshot inside the images.
[[nodiscard]] QString tagOf(const QString &id);

/// What can be done with a VM as it is now (SNAP-5).
struct Ability {
    /// Why no snapshot is possible; empty when it is.
    QString obstacle;
    /// Why the running state cannot be part of it; empty when it can.
    QString stateObstacle;
    /// The VM runs or is paused.
    bool active = false;
};
[[nodiscard]] Ability ability(const KnownVm &vm);

struct Request {
    QString name;
    QString description;
    /// Keep the memory and the devices too. Only for a VM that runs or is paused.
    bool withState = false;
    /// Made by the application itself, which may delete it later (ASN-2).
    bool automatic = false;
};

/// What was done, and what the user should know about it.
struct Outcome {
    Snapshot snapshot;
    QStringList notes;
};

/// Takes a snapshot of the VM as it is now.
[[nodiscard]] Result<Outcome> take(const KnownVm &vm, const Request &request);

/// What the running state of a snapshot uses of this computer and the user did not agree to yet
/// (CFG-36). Nothing for a snapshot without a running state.
[[nodiscard]] Result<QStringList> openThings(const KnownVm &vm, const QString &id);
/// Remembers that the VM may have all of it.
[[nodiscard]] Status agree(const KnownVm &vm, const QString &id);

struct RestoreOptions {
    /// Go on from the running state, when the snapshot has it.
    bool useState = true;
    /// Turn off a VM that runs. Without this a running VM is an error.
    bool turnOff = false;
};

/// Puts the VM back to a snapshot. What it has now is lost. @p all are all known VMs, for the
/// checks of a start.
[[nodiscard]] Result<Outcome> restore(const KnownVm &vm, const QList<KnownVm> &all, const QString &id, const RestoreOptions &options);

/// Deletes a snapshot, also of a running VM. The present state and the other snapshots stay.
[[nodiscard]] Result<Outcome> remove(const KnownVm &vm, const QString &id);

[[nodiscard]] Status edit(const QString &vmFolder, const QString &id, const QString &name, const QString &description);

/// An error when going back to a snapshot was interrupted, so that the parts of the VM do not belong
/// together.
[[nodiscard]] Status checkFinished(const QString &vmFolder);

/// The images that the snapshots of a VM need, as absolute paths. An index that cannot be read is an
/// error, because then nobody knows.
[[nodiscard]] Result<QStringList> images(const QString &vmFolder);
/// Those of them that are encrypted, also write-protected ones.
[[nodiscard]] Result<QStringList> encryptedImages(const QString &vmFolder);
/// An error when a snapshot needs this image (SNAP-10).
[[nodiscard]] Status checkUnused(const QString &vmFolder, const QString &imagePath);

} // namespace PlasmaVm::Snapshots
