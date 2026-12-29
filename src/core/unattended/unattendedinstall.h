// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "unattended/answerfile.h"
#include "unattended/linuxanswers.h"
#include "util/result.h"

#include <QByteArray>
#include <QJsonArray>
#include <QString>
#include <QStringList>
#include <QUuid>

#include <optional>

namespace PlasmaVm
{

struct KnownVm;

/// What `unattended.json` in the folder of a VM holds while a system installs itself (UNA-10, UNL-1).
struct UnattendedState {
    enum class Kind {
        Windows,
        Debian,
        Fedora,
    };
    Kind kind = Kind::Windows;
    /// For people, such as `Windows 11 Pro`.
    QString system;
    /// The guest agent will tell when everything is ready. Without it the user does.
    bool reportsReady = false;
    /// The drives whose CDs are taken out at the end, with the answers last.
    QStringList cdroms;
    /// Ready, and the drive for the answers can go when the VM is off.
    bool isReady = false;

    friend bool operator==(const UnattendedState &, const UnattendedState &) = default;

    [[nodiscard]] QByteArray toJson() const;
    [[nodiscard]] static Result<UnattendedState> fromJson(const QByteArray &data);
    /// Nothing when no installation was asked for, or its file is damaged.
    [[nodiscard]] static std::optional<UnattendedState> load(const QString &vmFolder);
};

/// An installation of Microsoft Windows, Debian or Fedora that runs without questions, from the CD with the answers to the moment that
/// the CDs are taken out.
///
/// A small program next to QEMU, the watcher, presses the key that the installer wants at its start and waits for the
/// guest agent. So it also goes on without the application.
namespace UnattendedInstall
{

inline constexpr QLatin1StringView StateFileName("unattended.json");
/// It has the password of the account in it, so only the user can read it (UNA-7).
inline constexpr QLatin1StringView DiscFileName("unattended.iso");

/// Whether a VM with this hardware can have its Windows installed unattended (UNA-4).
[[nodiscard]] Status checkHardware(DiskBus disk, bool driversCd);

/// Makes the CD in the folder of a new VM and puts it in a drive. @p config is not saved. Its other CDs are those that
/// the installation needs.
[[nodiscard]] Status prepare(const QString &vmFolder, VmConfig &config, const WindowsAnswers &answers, bool driversCd);

/// The same for Linux. Debian starts from the disc with the answers, so that comes before its ISO file in @p bootOrder.
[[nodiscard]] Status prepare(const QString &vmFolder, VmConfig &config, const LinuxAnswers &answers, QStringList &bootOrder);

/// True while the installation is not ready.
[[nodiscard]] bool isInstalling(const QString &vmFolder);
/// An error while it is not ready: a copy of the VM would have the password in it.
[[nodiscard]] Status checkReady(const QString &vmFolder, const QString &vmName);

/// Takes the CDs out and removes the answers. Also what the user says when nothing else can tell that it is ready.
[[nodiscard]] Status finish(const KnownVm &vm);
/// Removes the empty drive of a VM that is off now.
void tidy(const QString &vmFolder);
/// Removes both files. For a VM that is deleted.
void removeFiles(const QString &vmFolder);

[[nodiscard]] Status startWatcher(const VmConfig &config, const QString &vmFolder);
/// The watcher itself. Runs until the installation is ready or the VM ends.
int watch(const QUuid &uuid);

/// How far the installer is, by the bytes that the guest read and wrote since QEMU started.
/// Until this much it can still be waiting for a key (UNA-5).
inline constexpr qint64 StartedBytes = 32LL * 1024 * 1024;
[[nodiscard]] qint64 usedBytes(const QJsonArray &blockStatistics);
/// Whether the file systems, as the guest agent names them, are those of an installed Linux and not of its installer,
/// which can have an agent too.
[[nodiscard]] bool isInstalledLinux(const QJsonArray &fileSystems);

} // namespace UnattendedInstall

} // namespace PlasmaVm
