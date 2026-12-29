// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

#include <functional>

namespace PlasmaVm::PartitionTable
{

/// What a partition begins with. Only what is recognised here is ever offered to the system of the user (BRW-27).
enum class Content {
    Unknown,
    Fat,
    ExFat,
    Ntfs,
    Ext,
    Btrfs,
    Xfs,
    F2fs,
    Iso9660,
    Luks,
    BitLocker,
    Lvm,
    Raid,
    Swap,
    ReFs,
};

struct Part {
    /// As Linux counts them. 0 for a disk without partitions.
    int number = 0;
    qint64 offset = 0;
    qint64 size = 0;
    /// Of the table or of the file system; often empty.
    QString name = {};
    Content content = Content::Unknown;

    friend bool operator==(const Part &, const Part &) = default;
};

/// Gives a piece of the disk, or less at its end.
using ReadAt = std::function<QByteArray(qint64 offset, qint64 size)>;

inline constexpr qsizetype MaxParts = 256;

/// The partitions of a disk with GPT or MBR, or one part for a disk without. Everything in it is untrusted.
/// Empty for a disk with nothing on it.
[[nodiscard]] QList<Part> read(const ReadAt &readAt, qint64 diskSize);

/// What is in this piece of the disk. Its name goes to @p name when it has one.
[[nodiscard]] Content contentOf(const ReadAt &readAt, qint64 offset, qint64 size, QString *name = nullptr);

/// The kernel can show the files in it.
[[nodiscard]] bool isMountable(Content content);

/// It has to be unlocked first.
[[nodiscard]] bool isEncrypted(Content content);

/// Such as "NTFS"; for the user.
[[nodiscard]] QString nameOf(Content content);

} // namespace PlasmaVm::PartitionTable
