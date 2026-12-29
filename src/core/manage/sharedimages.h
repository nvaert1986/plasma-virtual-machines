// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "registry/registry.h"
#include "util/result.h"

#include <QList>
#include <QString>
#include <QStringList>
#include <QUuid>

/// Disk images that several VMs build on (COPY-3).
///
/// A linked clone has only the differences to an image in the folder of another VM. What needs an image
/// is read from the images themselves, so that a copied or renamed clone counts too. A clone on a drive
/// that is not connected now cannot be asked, so the original also has a list of its clones.
namespace PlasmaVm::SharedImages
{

/// A clone as the folder of the original knows it.
struct Clone {
    QUuid uuid;
    QString name;
    QString folder;
    /// The file system it was made on. A drive that is not connected leaves an empty folder in its place,
    /// in which the clone only seems to be deleted.
    QString volume = {};

    friend bool operator==(const Clone &, const Clone &) = default;
};

inline constexpr int MaxClones = 1000;

[[nodiscard]] QByteArray toJson(const QList<Clone> &clones);
[[nodiscard]] Result<QList<Clone>> fromJson(const QByteArray &data);

struct Part {
    QString file;
    QString format;
};
/// An image and all that it builds on, as real paths. The first one is the image itself. What cannot be
/// read ends the list. A format is never guessed from the content, which a guest writes.
[[nodiscard]] QList<Part> parts(const QString &image, const QString &format);
/// Only the files of that.
[[nodiscard]] QStringList chain(const QString &image, const QString &format);

/// The file of a chain that does not exist, or empty.
[[nodiscard]] QString missingPart(const QString &image, const QString &format);

/// All images that the disks of a VM need, as real paths.
[[nodiscard]] QStringList neededFiles(const QString &vmFolder, const VmConfig &config);

/// The names of other VMs whose disks build on those of @p images that are in the folder of this VM.
/// What is elsewhere belongs to another one, and is never deleted or moved with this VM. @p all are
/// all known VMs.
[[nodiscard]] QStringList users(const QString &vmFolder, const QStringList &images, const QList<KnownVm> &all);

/// An error that names the clones, when there are any.
[[nodiscard]] Status checkUnused(const QString &vmFolder, const QStringList &images, const QList<KnownVm> &all);

/// Adds a clone to the list of the original. The caller holds the lock of @p vmFolder.
[[nodiscard]] Status remember(const QString &vmFolder, const Clone &clone);

/// A clone gets another folder or number: @p as is added to the lists of the originals that know it as
/// @p knownAs. This comes before the change itself, so that it is never unknown.
[[nodiscard]] Status announce(const QString &cloneFolder, const VmConfig &config, const QUuid &knownAs, const Clone &as);
/// The folders of the VMs that have a list of clones and images that @p config builds on.
[[nodiscard]] QStringList originals(const QString &cloneFolder, const VmConfig &config);
/// The clone is not in @p oldFolder any more. When this fails for one of @p originals, it keeps its images
/// longer than necessary.
void withdraw(const QStringList &originals, const QUuid &uuid, const QString &oldFolder);

/// Which file system a folder is on, by something that stays the same when it is connected again.
[[nodiscard]] QString volumeOf(const QString &folder);
/// The file with the list.
[[nodiscard]] QString listFile(const QString &vmFolder);

/// Deletes an image and what it builds on, as far as those are in the folder of the VM and nothing else
/// needs them. @p remaining is what the VM still has.
void removeImage(const QString &vmFolder, const QString &image, const QString &format, const VmConfig &remaining, const QList<KnownVm> &all);

} // namespace PlasmaVm::SharedImages
