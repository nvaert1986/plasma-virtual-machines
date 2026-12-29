// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "qemu/qemuimg.h"
#include "util/result.h"
#include "util/taskcontrol.h"

#include <QString>
#include <QStringList>

#include <optional>

namespace PlasmaVm::DiskImport
{

/// The formats that can be imported, by the names QEMU gives them (IMP-1).
[[nodiscard]] QStringList supportedFormats();

/// A format name as users know it, such as `VDI (VirtualBox)`.
[[nodiscard]] QString formatLabel(const QString &format);

/// Finds out what kind of image a file is and whether it can be imported (IMP-2, IMP-3).
///
/// The format `raw` in the result means that the content was not recognised; the caller
/// asks the user before importing such a file.
[[nodiscard]] Result<ImageInfo> inspect(const QString &qemuImg, const QString &absolutePath);

/// Refuses images that take content from files they should not (IMP-3).
[[nodiscard]] Status checkReferences(const ImageInfo &info, const QString &absolutePath);

/// Converts @p source, which has the stated format, into the new qcow2 image
/// @p destination. The source is only read. On failure or cancellation no file is left
/// behind (IMP-4).
[[nodiscard]] Status convert(const QString &qemuImg,
                             const QString &source,
                             const QString &format,
                             const QString &destination,
                             const TaskControl &control = {},
                             const QString &newFormat = QStringLiteral("qcow2"));

/// Copies the whole content of an image into a new one without a backing file and without
/// snapshots, as qcow2, raw or encrypted. For images of a VM: what they refer to was agreed to (CFG-36), so it is not
/// checked here.
[[nodiscard]] Status flatten(const QString &qemuImg,
                             const QString &source,
                             const QString &format,
                             const QString &destination,
                             const TaskControl &control = {},
                             const QString &newFormat = QStringLiteral("qcow2"));

/// Whether two images have the same content for a guest. An error when they have not.
[[nodiscard]] Status compare(const QString &qemuImg,
                             const QString &one,
                             const QString &oneFormat,
                             const QString &other,
                             const QString &otherFormat,
                             const TaskControl &control = {});

/// Reads the last progress value from the output of `qemu-img convert -p`.
[[nodiscard]] std::optional<int> parseProgress(const QByteArray &output);

/// Free space for the user on the file system that holds @p folder, or will hold it.
[[nodiscard]] std::optional<qint64> freeSpace(const QString &folder);

} // namespace PlasmaVm::DiskImport
