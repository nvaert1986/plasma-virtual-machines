// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "browse/partitiontable.h"
#include "registry/registry.h"
#include "util/result.h"

#include <QList>
#include <QString>
#include <QUuid>

#include <optional>

/// Looking at the files in the disk image of a VM that is off (spec 014).
///
/// QEMU shows the image as an ordinary file, with a temporary layer over it, and UDisks mounts partitions of that. A unit
/// of systemd holds it all, and ends when nobody used it for a while (BRW-19).
namespace PlasmaVm::Browsing
{

/// A disk that the user chose. Only these can be opened through an address (BRW-26).
struct Choice {
    /// Part of the address: letters of the title and a number that belongs to the image.
    QString id;
    QString title;
    QString image;
    /// As QemuImg names it.
    QString format;
    /// The name of a snapshot inside the image; empty for how it is now.
    QString snapshot;
    /// The user read the warning (BRW-14).
    bool agreed = false;

    friend bool operator==(const Choice &, const Choice &) = default;
};

/// Remembers an image, after looking whether it can be opened at all. An image that is known keeps its answer to the
/// warning. @p vms are all known ones: a VM that uses it has to be off, and only their images may build on others (BRW-17).
[[nodiscard]] Result<Choice> choose(const QString &image, const QString &snapshot, const QString &title, const QList<KnownVm> &vms);
/// A disk of a VM, with the name of a snapshot of it when @p snapshotId is not empty.
[[nodiscard]] Result<Choice> chooseDisk(const KnownVm &vm, const QString &diskId, const QString &snapshotId, const QList<KnownVm> &vms);
[[nodiscard]] Result<Choice> find(const QString &id);
[[nodiscard]] Status agree(const QString &id);
/// What the user has to know the first time.
[[nodiscard]] QString warning(const Choice &choice);
/// `vmfiles:/<id>/`
[[nodiscard]] QString address(const Choice &choice);

[[nodiscard]] QByteArray toJson(const Choice &choice);
/// @p id is the name of the file it comes from.
[[nodiscard]] Result<Choice> fromJson(const QByteArray &data, const QString &id);

/// For GuestFiles::Use, which whoever looks at files holds.
[[nodiscard]] QString inUseFile(const QString &id);
/// Another file, or none, when it was ended since.
[[nodiscard]] QString sessionFile(const QString &id);

struct View {
    PartitionTable::Part part;
    /// Where its files are, when it is open.
    QString mountPoint;
};

/// What is needed on this computer: the programs, UDisks and FUSE. The error says how to get it.
[[nodiscard]] Status checkComputer();

/// Starts it, or takes what is there. An encrypted image needs a DiskKey::Scope.
[[nodiscard]] Result<QList<View>> open(const QString &id, const QList<KnownVm> &vms);

struct Key {
    /// Typed by the user, or the content of a file.
    QByteArray secret;
    bool isFile = false;
};
/// Mounts a partition and gives its folder. Fails with ErrorCode::Password for an encrypted one without the right key.
[[nodiscard]] Result<QString> reach(const QString &id, int part, const std::optional<Key> &key = {});

[[nodiscard]] Status end(const QString &id);
/// Those that are open now.
[[nodiscard]] QList<Choice> active();
/// Those of them that hold an image which this VM wants to write (BRW-4).
[[nodiscard]] QList<Choice> activeFor(const KnownVm &vm);

/// For whatever changes an image of this VM: ends what nobody uses any more. Fails with ErrorCode::FilesOpen when
/// somebody does.
[[nodiscard]] Status makeRoom(const KnownVm &vm);
/// Ends it anyway.
[[nodiscard]] Status endFor(const KnownVm &vm);

/// What the unit runs. Returns the exit code.
[[nodiscard]] int serve(const QString &id);
/// Gives everything back, also after a crash.
[[nodiscard]] Status cleanUp(const QString &id, bool force);

} // namespace PlasmaVm::Browsing
