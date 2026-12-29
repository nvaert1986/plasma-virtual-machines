// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "unattended/linuxmedia.h"
#include "util/result.h"

#include <QByteArray>
#include <QList>
#include <QString>

namespace PlasmaVm
{

/// What the installer of a Linux distribution asks, answered beforehand (UNL-1).
struct LinuxAnswers {
    enum class Desktop {
        None,
        Plasma,
        Gnome,
    };
    LinuxMedium medium;
    QString hostName;
    QString userName;
    /// As PasswordHash makes it. The password itself is nowhere (UNL-2).
    QString passwordHash;
    /// Such as `en_GB`.
    QString language;
    /// As xkeyboard-config names it, such as `us(intl)`.
    QString keyboard;
    /// Such as `Europe/London`.
    QString timeZone;
    Desktop desktop = Desktop::None;

    [[nodiscard]] Status check() const;
};

namespace LinuxInstall
{

struct Language {
    /// Such as `en_GB`.
    QString id;
    /// Such as `English (United Kingdom)`.
    QString name;
};
/// Those that both distributions have, sorted by name.
[[nodiscard]] const QList<Language> &languages();
[[nodiscard]] QList<QByteArray> timeZones();

/// Answers with a proposal for everything but the account, from what this computer has.
[[nodiscard]] LinuxAnswers proposal(const LinuxMedium &medium, const QString &vmName);

/// The answers for Debian, which it calls a preseed file.
[[nodiscard]] QByteArray preseed(const LinuxAnswers &answers);
/// The answers for Fedora, which it calls a kickstart file.
[[nodiscard]] QByteArray kickstart(const LinuxAnswers &answers);

/// The disc with the answers. That of Debian is also the one from which the installer starts.
[[nodiscard]] Result<QByteArray> disc(const LinuxAnswers &answers);

} // namespace LinuxInstall

} // namespace PlasmaVm
