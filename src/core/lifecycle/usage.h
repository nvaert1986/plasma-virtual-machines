// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QByteArray>
#include <QJsonValue>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QUuid>

#include <optional>

/// What a running VM uses of this computer (USE-5). Nothing here runs by itself: whoever shows it asks.
namespace PlasmaVm::Usage
{

/// Bytes in two directions, seen from the guest.
struct Traffic {
    qint64 in = 0;
    qint64 out = 0;

    friend bool operator==(const Traffic &, const Traffic &) = default;
};

/// Counters since some moment in the past.
struct Counters {
    /// On a clock that never goes back.
    qint64 atMs = 0;
    /// Of all processors together.
    qint64 cpuMicroseconds = 0;
    qint64 memoryBytes = 0;
    /// Of each card that can be measured, by a name of its own.
    QMap<QString, Traffic> network;
    /// There are also cards on NAT, whose traffic nobody counts.
    bool uncountedCards = false;
    /// Read from QEMU by the caller; in is what the guest reads.
    std::optional<Traffic> disk;
};

/// What happened between two moments.
struct Point {
    qint64 atMs = 0;
    /// 1 when all processors of the VM are busy.
    double processor = 0;
    qint64 memoryBytes = 0;
    struct Rate {
        double in = 0;
        double out = 0;
    };
    std::optional<Rate> network;
    std::optional<Rate> disk;
};
/// Empty when the counters are not of the same run.
[[nodiscard]] std::optional<Point> between(const Counters &before, const Counters &after, int processors);

/// Asks systemd, the kernel and the switches of internal networks. Not the disks. Takes a few milliseconds,
/// but can take longer, so it does not belong in the thread of a window.
[[nodiscard]] Result<Counters> read(const QUuid &vm);

/// The parts of read() that take text from outside.
[[nodiscard]] std::optional<qint64> processorTime(const QByteArray &cpuStat);
/// Memory that cannot be given back at once, so without the cache of the disk images.
[[nodiscard]] qint64 memoryOf(const QByteArray &memoryStat);
/// The line of one card in what a switch says.
[[nodiscard]] std::optional<Traffic> cardTraffic(const QByteArray &counters, const QString &cardNumber);
/// The interface that a descriptor belongs to, or empty.
[[nodiscard]] QString interfaceOf(const QByteArray &fdInfo);
/// The answer of QEMU to `query-blockstats`.
[[nodiscard]] Traffic diskTraffic(const QJsonValue &blockStats);

} // namespace PlasmaVm::Usage
