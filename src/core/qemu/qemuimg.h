// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "util/result.h"

#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>

#include <memory>

namespace PlasmaVm
{

struct ImageInfo {
    /// A moment that is kept inside the image.
    struct Snapshot {
        QString tag;
        QDateTime created;
    };

    QString format;
    qint64 virtualSizeBytes = 0;
    /// Space the image takes on disk.
    qint64 actualSizeBytes = 0;
    /// Other files the image reads its content from: a backing file, a data file or
    /// separate extents. As the image names them, which may be relative to its folder.
    QStringList otherFiles;
    /// The image is only the difference to a backing file.
    bool hasBackingFile = false;
    /// There are snapshots inside the image.
    bool hasSnapshots = false;
    QList<Snapshot> snapshots = {};
    bool encrypted = false;
    /// That file as QEMU opens it, and its format when the image tells.
    QString backingFile;
    QString backingFormat;
};

class SecretFile;

namespace QemuImg
{

/// In place of a format: qcow2 in a LUKS container (STO-11). Everything here that takes the name of a
/// format takes this one, and then needs a DiskKey::Scope.
inline constexpr QLatin1StringView EncryptedFormat{"qcow2-luks"};

/// What the image of a disk is, for everything here.
[[nodiscard]] QString formatOf(const DiskConfig &disk);

/// How one image is given to qemu-img. For one run: the password can be read once.
struct ImageArguments {
    /// Before the image: its format, or that a description of it follows.
    QStringList options;
    QString image;
    /// Null for an image without a password.
    std::shared_ptr<SecretFile> key;

    [[nodiscard]] QList<int> descriptors() const;
};
[[nodiscard]] Result<ImageArguments> argumentsFor(const QString &absolutePath, const QString &format);

/// The error of qemu-img for the user, with its last line; ErrorCode::Password when that was wrong.
[[nodiscard]] Error errorOf(const QString &message, const QByteArray &standardError);

/// Whether a file is a LUKS container. For that no password is needed.
[[nodiscard]] bool isLuks(const QString &program, const QString &absolutePath);

/// Creates an empty encrypted image with the password of the present DiskKey::Scope.
[[nodiscard]] Status createEncrypted(const QString &program, const QString &absolutePath, qint64 sizeBytes);

/// The places for passwords in the header of an encrypted image, by their numbers.
struct PasswordPlaces {
    QList<int> used;
    QList<int> unused;
};
[[nodiscard]] Result<PasswordPlaces> passwordPlaces(const QString &program, const QString &absolutePath);
/// Gives an encrypted image another password, next to the present one, in a place that is unused.
[[nodiscard]] Status addPassword(const QString &program, const QString &absolutePath, const QByteArray &present, const QByteArray &added, int place);
/// Empties a place. @p present is a password that stays.
[[nodiscard]] Status removePassword(const QString &program, const QString &absolutePath, const QByteArray &present, int place);

/// Largest `qemu-img info` output that is accepted.
inline constexpr qint64 MaxInfoBytes = 1024LL * 1024;

/// Parses the JSON printed by `qemu-img info --output=json` (STO-5).
[[nodiscard]] Result<ImageInfo> parseInfo(const QByteArray &json);

/// Reads format and size of an image file.
/// @p format names the format when it is known; otherwise qemu-img detects it.
[[nodiscard]] Result<ImageInfo> info(const QString &program, const QString &absolutePath, const QString &format = {});

/// Creates an empty qcow2 image. Fails when the file exists.
[[nodiscard]] Status createQcow2(const QString &program, const QString &absolutePath, qint64 sizeBytes);

/// Makes an image larger that nothing uses. qemu-img refuses while a VM holds its lock.
[[nodiscard]] Status grow(const QString &program, const QString &absolutePath, const QString &format, qint64 sizeBytes);

/// Creates a qcow2 image that has only the differences to @p backing. A backing file that is not an
/// absolute path is found from the folder of the new image.
[[nodiscard]] Status createOverlay(const QString &program, const QString &absolutePath, const QString &backing, const QString &backingFormat, qint64 sizeBytes);

/// Whether nothing was written yet to a qcow2 image with a backing file. False when that is not known.
[[nodiscard]] bool isUntouched(const QString &program, const QString &absolutePath);

/// How large a qcow2 image with the whole content of this one becomes, with all it builds on.
[[nodiscard]] Result<qint64> neededBytes(const QString &program, const QString &absolutePath, const QString &format);

} // namespace QemuImg

} // namespace PlasmaVm
