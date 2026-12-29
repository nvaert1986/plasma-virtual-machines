// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QByteArray>
#include <QList>
#include <QString>

#include <optional>

class QIODevice;

namespace PlasmaVm
{

/// Reads files from a UDF image, which is how Microsoft makes its ISO files. Only reading, and only the simple
/// kind of UDF on a disc that was written in one go. Everything in the image is untrusted.
class UdfImage
{
public:
    /// A file in the image: where its parts are.
    struct File {
        struct Extent {
            /// Place in the image. Absent for a part without content, which reads as zeros.
            std::optional<qint64> offset;
            qint64 size = 0;
        };
        qint64 size = 0;
        bool isFolder = false;
        QList<Extent> extents;
        /// The content of a small file that has no place of its own.
        QByteArray embedded;
    };

    /// @p device must be open and stay open as long as this exists.
    [[nodiscard]] static Result<UdfImage> open(QIODevice *device);

    /// @p path has slashes and no slash at the begin; upper and lower case are the same.
    [[nodiscard]] Result<File> find(const QString &path) const;

    /// Reads a part of a file. It is an error when the file has less.
    [[nodiscard]] Result<QByteArray> read(const File &file, qint64 offset, qint64 size) const;

private:
    explicit UdfImage(QIODevice *device)
        : m_device(device)
    {
    }

    [[nodiscard]] Result<QByteArray> readBlock(qint64 block) const;
    [[nodiscard]] Result<File> readEntry(qint64 block) const;
    [[nodiscard]] Status addExtents(File &file, QByteArrayView descriptors, int kind) const;
    [[nodiscard]] std::optional<qint64> lookUp(QByteArrayView folder, const QString &name) const;

    QIODevice *m_device;
    /// First sector and number of sectors of the partition; places in it count from there.
    qint64 m_partition = 0;
    qint64 m_partitionSize = 0;
    qint64 m_root = 0;
};

} // namespace PlasmaVm
