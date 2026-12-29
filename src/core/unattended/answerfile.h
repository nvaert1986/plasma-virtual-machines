// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "unattended/windowsmedia.h"
#include "util/result.h"

#include <QByteArray>
#include <QList>
#include <QString>

namespace PlasmaVm
{

/// What the installer of Microsoft Windows asks, answered beforehand (UNA-3).
struct WindowsAnswers {
    WindowsEdition edition;
    QString computerName;
    QString userName;
    QString password;
    /// As Windows names it, such as `0409:00020409`. One of WindowsRegional::keyboards().
    QString keyboard;
    /// How dates and numbers look, such as `nl-NL`. One of WindowsRegional::regions().
    QString region;
    /// Such as `W. Europe Standard Time`.
    QString timeZone;
    /// Empty: the installer goes on without one, and Windows is not activated.
    QString productKey;
    /// A PowerShell script that runs once at the end (UNA-9).
    QByteArray ownScript;

    [[nodiscard]] Status check() const;
};

/// Choices for the region with the names that Windows uses.
namespace WindowsRegional
{

struct Choice {
    QString id;
    QString name;
    /// For a keyboard: the layout of this computer that is the same, for typing a text (KEY-2).
    QString layout = {};
};
[[nodiscard]] const QList<Choice> &keyboards();
[[nodiscard]] const QList<Choice> &regions();
/// Sorted by name.
[[nodiscard]] const QList<Choice> &timeZones();

/// The proposals: what this computer has, or a common choice when Windows has no such thing.
[[nodiscard]] QString keyboardFor(const QString &layoutId);
[[nodiscard]] QString regionFor(const QString &localeName);
[[nodiscard]] QString timeZoneFor(const QByteArray &ianaId);

} // namespace WindowsRegional

/// The files on the CD with the answers (UNA-7).
namespace AnswerFile
{

/// The file that the script makes when it is done, by which the application knows that everything is ready (UNA-10).
inline constexpr QLatin1StringView ReadyMark(R"(C:\Windows\Temp\pvm-setup.done)");

/// What the installer has to know about the VM.
struct Machine {
    bool uefi = true;
    DiskBus disk = DiskBus::Sata;
    NicModel nic = NicModel::E1000e;
    /// The CD of the virtio-win project is in another drive.
    bool driversCd = false;
    /// The clock of the VM runs on UTC. Windows takes it for local time unless it is told.
    bool utcClock = false;
};

/// A name for the computer from the name of the VM. Windows takes at most fifteen characters.
[[nodiscard]] QString computerNameFor(const QString &vmName);

/// Answers with a proposal for everything but the account, from what this computer has (UNA-3).
[[nodiscard]] WindowsAnswers proposal(const WindowsEdition &edition, const QString &vmName);

/// `Autounattend.xml`. With @p hidden the passwords and the key are replaced by a word (UNA-13).
[[nodiscard]] QByteArray xml(const WindowsAnswers &answers, const Machine &machine, bool hidden = false);

/// The script that runs at the first login: the script of the user, the guest tools, and tidying up.
[[nodiscard]] QByteArray script(const WindowsAnswers &answers, const Machine &machine);

/// The whole CD.
[[nodiscard]] Result<QByteArray> disc(const WindowsAnswers &answers, const Machine &machine, bool hidden = false);

/// The folder with drivers for an edition on the CD of the virtio-win project, such as `w11`.
[[nodiscard]] QString driverFolder(const WindowsEdition &edition);

} // namespace AnswerFile

} // namespace PlasmaVm
