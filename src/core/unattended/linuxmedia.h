// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QByteArray>
#include <QString>

class QIODevice;

namespace PlasmaVm
{

/// The installer of a Linux distribution that can work without questions (UNL-1).
struct LinuxMedium {
    enum class Family {
        Debian,
        Fedora,
    };
    Family family = Family::Debian;
    /// For people, such as `Debian 13.8.0`.
    QString name;
    /// Debian only: the part of the ISO file from which UEFI starts, with the signed boot loader in it.
    QByteArray bootImage;

    friend bool operator==(const LinuxMedium &, const LinuxMedium &) = default;
};

/// What an ISO file of Linux installs, read from the file itself. Everything in it is untrusted.
namespace LinuxMedia
{

[[nodiscard]] Result<LinuxMedium> readIso(const QString &path);
[[nodiscard]] Result<LinuxMedium> read(QIODevice *device);

} // namespace LinuxMedia

} // namespace PlasmaVm
