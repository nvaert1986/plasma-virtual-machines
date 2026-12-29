// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "util/result.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

namespace PlasmaVm
{

/// A UEFI image of the distribution with the matching template for the variable store.
struct UefiImage {
    QString codeFile;
    DiskFormat codeFormat = DiskFormat::Raw;
    QString variablesTemplate;
    DiskFormat variablesFormat = DiskFormat::Raw;
    /// Patterns of the machine types it is made for, such as `pc-q35-*`.
    QStringList machines;
    /// Has Secure Boot, with the usual keys in the template.
    bool secureBoot = false;

    friend bool operator==(const UefiImage &, const UefiImage &) = default;
};

/// Finds UEFI images through QEMU's firmware description files (FW-1).
namespace UefiImages
{

/// Largest description file that is accepted.
inline constexpr qint64 MaxDescriptionBytes = 64LL * 1024;

/// Reads one description file. No value: a valid file about firmware that is not suitable,
/// for example for another processor.
[[nodiscard]] Result<std::optional<UefiImage>> parseDescription(const QByteArray &json);

/// The folders with description files, the most important one first.
[[nodiscard]] QStringList descriptionFolders();

/// All suitable images of which the files exist, the most preferred one first.
[[nodiscard]] QList<UefiImage> available(const QStringList &folders = descriptionFolders());

/// Size of a variable store as the guest sees it.
[[nodiscard]] Result<qint64> variablesSize(const QString &file, DiskFormat format);

/// The first image for this machine type, with or without Secure Boot.
[[nodiscard]] std::optional<UefiImage> choose(const QList<UefiImage> &images, const QString &machineVersion, bool secureBoot);

/// The image a VM with UEFI runs: one that fits its own variable store (FW-2).
[[nodiscard]] Result<UefiImage> forVm(const VmConfig &config, const QList<UefiImage> &images);

/// Makes the variable store of @p config in @p folder from the template of a suitable image,
/// and records its format and size. An existing store is kept under another name, whose path
/// is returned; an empty path means that there was none (FW-5).
[[nodiscard]] Result<QString> makeVariables(VmConfig &config, const QString &folder, const QList<UefiImage> &images);

} // namespace UefiImages

} // namespace PlasmaVm
