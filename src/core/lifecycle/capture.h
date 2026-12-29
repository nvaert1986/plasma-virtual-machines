// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QDateTime>
#include <QString>
#include <QUuid>

namespace PlasmaVm
{

class QmpClient;
struct NicConfig;

/// The traffic of a network card in a file that Wireshark reads (NET-28 to NET-30).
///
/// QEMU writes the file, and knows no largest size. A small program next to it, in a unit that ends
/// with the VM, looks at the size and at the free space, and ends the capture. However that program
/// ends, systemd then takes the filter out of QEMU.
namespace Capture
{

constexpr qint64 MinBytes = 1024LL * 1024;
constexpr qint64 DefaultBytes = 1024LL * 1024 * 1024;
/// A capture ends when the disk has less room left than this.
constexpr qint64 MinFreeBytes = 1024LL * 1024 * 1024;

/// What `capture-net0.json` in the runtime directory of a VM holds.
struct State {
    QString nic;
    QString file;
    qint64 maxBytes = DefaultBytes;
    QDateTime started;
    /// Why it ended by itself; empty while it runs.
    QString ended = {};

    friend bool operator==(const State &, const State &) = default;

    [[nodiscard]] QByteArray toJson() const;
    [[nodiscard]] static Result<State> fromJson(const QByteArray &data);
};

/// The captures of a running VM, by card, with those that ended by themselves.
[[nodiscard]] QList<State> all(const QString &runtimeDir);

/// Whether the traffic of a card goes around QEMU, so that there is nothing to capture (NET-30).
[[nodiscard]] bool goesAroundQemu(const NicConfig &nic);

/// The file for a capture that begins now, in the folder of the VM.
[[nodiscard]] QString defaultFile(const QString &vmFolder, const QString &nic);

/// Why a capture has to end, or empty. A pure function.
[[nodiscard]] QString reasonToEnd(qint64 fileBytes, qint64 maxBytes, qint64 freeBytes);

/// Starts a capture. @p file must not exist.
[[nodiscard]] Status start(const QUuid &uuid, const QString &nic, const QString &file, qint64 maxBytes);
/// Ends it and returns what it was. The file stays.
[[nodiscard]] Result<State> stop(const QUuid &uuid, const QString &nic);

/// The program in the unit.
int watch(const QUuid &uuid, const QString &nic);
/// Ends the capture of a card that is being removed. The caller has the connection to QEMU, for which
/// stop() would wait.
void endWith(QmpClient &client, const QUuid &uuid, const QString &nic);
/// Takes the filter out of QEMU, when that still runs.
[[nodiscard]] Status removeFilter(const QUuid &uuid, const QString &nic);

/// After the end of the watcher, whatever ended it: takes the filter out and says so in the state.
void finish(const QUuid &uuid, const QString &nic);

} // namespace Capture

} // namespace PlasmaVm
