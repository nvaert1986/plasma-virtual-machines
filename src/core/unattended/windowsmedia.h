// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QByteArray>
#include <QList>
#include <QString>

class QIODevice;

namespace PlasmaVm
{

/// One edition of Microsoft Windows that an ISO file installs.
struct WindowsEdition {
    /// The name by which the installer finds it, such as `Windows Server 2025 SERVERSTANDARD`.
    QString name;
    /// For people, such as `Windows Server 2025 Standard (Desktop Experience)`.
    QString displayName;
    int build = 0;
    /// Such as `en-GB`.
    QString language;
    bool isServer = false;
    bool is64Bit = false;

    friend bool operator==(const WindowsEdition &, const WindowsEdition &) = default;

    /// Whether it can be installed unattended: Windows 10 and Server 2016 and later, 64-bit.
    [[nodiscard]] bool isSupported() const;
};

/// What an ISO file of Microsoft Windows installs, read from the file itself (UNA-2). Everything in it is untrusted.
namespace WindowsMedia
{

[[nodiscard]] Result<QList<WindowsEdition>> readIso(const QString &path);
[[nodiscard]] Result<QList<WindowsEdition>> read(QIODevice *device);

/// The description at the end of an `install.wim`, which is XML in UTF-16.
[[nodiscard]] Result<QList<WindowsEdition>> parseDescription(const QByteArray &data);

} // namespace WindowsMedia

} // namespace PlasmaVm
