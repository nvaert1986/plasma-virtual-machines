// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "registry/registry.h"
#include "util/result.h"

#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>
#include <QUuid>

/// Which files belong to virtual machines, and what an image is (CFG-47). For the file manager and scripts.
namespace PlasmaVm::ImageUse
{

/// A VM that needs an image.
struct User {
    QUuid vm;
    QString name;
    QString folder;
    /// Its disk is another image, that builds on this one.
    bool asBase = false;

    friend bool operator==(const User &, const User &) = default;
};

struct Image {
    /// The real path.
    QString file;
    /// Other paths by which VMs know it, for example through a link to another drive.
    QStringList otherPaths = {};
    QList<User> users;

    friend bool operator==(const Image &, const Image &) = default;
};

/// The disk images of all VMs, with those they build on.
[[nodiscard]] QList<Image> all(const QList<KnownVm> &vms);
[[nodiscard]] QList<User> usersOf(const QString &file, const QList<KnownVm> &vms);

/// A moment that is kept inside an image.
struct SnapshotInside {
    QString name;
    QDateTime created;
};

struct Properties {
    QString format;
    /// What the guest sees. Unknown for an encrypted image without its password.
    std::optional<qint64> virtualSizeBytes;
    qint64 actualSizeBytes = 0;
    bool encrypted = false;
    /// What it builds on, as the image names it; often empty. It is not opened (DOL-23).
    QString backingFile;
    QList<SnapshotInside> snapshots;
};

/// The format of an image by its first and its last bytes, as QEMU names it. Fails for an image that has its
/// content in other files, because QEMU would open those.
[[nodiscard]] Result<QString> formatOf(const QByteArray &head, const QByteArray &tail);

/// Reads an image without locking or changing it. @p users tell the names of the snapshots.
[[nodiscard]] Result<Properties> properties(const QString &file, const QList<User> &users);

/// Whether the file manager marks what belongs to a VM (DOL-18).
[[nodiscard]] bool marksAreShown();
[[nodiscard]] Status showMarks(bool shown);

} // namespace PlasmaVm::ImageUse
