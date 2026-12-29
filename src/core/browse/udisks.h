// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QByteArray>
#include <QString>

/// The parts of UDisks for the partitions of an image (BRW-22, BRW-23). Things have the names of their D-Bus objects.
namespace PlasmaVm::Udisks
{

/// A part of an open file becomes a device. UDisks keeps the file open itself.
[[nodiscard]] Result<QString> setUpLoop(int file, qint64 offset, qint64 size);
/// Opens an encrypted partition and gives the device with its content. @p key is what the user typed, or the content of
/// a file with the key.
[[nodiscard]] Result<QString> unlock(const QString &device, const QByteArray &key, bool isFile);
/// What UDisks found on a device, such as ext4; empty when nothing.
[[nodiscard]] QString contentOf(const QString &device);
/// Whether another device has a file system with the same number that is mounted now.
[[nodiscard]] bool isTwin(const QString &device);
/// Mounts read-only, without programs and devices, and gives the folder.
[[nodiscard]] Result<QString> mount(const QString &device);

/// @p force also when a program still uses it. Nothing to do counts as done, for these three.
[[nodiscard]] Status unmount(const QString &device, bool force);
[[nodiscard]] Status lock(const QString &device);
[[nodiscard]] Status removeLoop(const QString &device);

} // namespace PlasmaVm::Udisks
