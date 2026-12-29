// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "util/result.h"

#include <QByteArray>
#include <QJsonValue>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVersionNumber>

namespace PlasmaVm
{

struct MachineType {
    QString name;
    bool deprecated = false;

    friend bool operator==(const MachineType &, const MachineType &) = default;
};

/// What the installed QEMU offers (PRB-1).
struct QemuInfo {
    QVersionNumber version;
    QList<MachineType> machines;
    QStringList devices;
    QStringList netdevs;
    QStringList displays;
    QStringList audiodevs;
    /// The processor functions it knows (ADV-3).
    QStringList cpuFunctions;
    /// The functions of Hyper-V that it can offer on this computer (ADV-13). Empty when KVM cannot be used.
    QStringList hypervFunctions;
    /// Built with SPICE, which other viewers need (SPC-1).
    bool hasSpice = false;

    friend bool operator==(const QemuInfo &, const QemuInfo &) = default;

    [[nodiscard]] bool hasMachine(const QString &name) const;
    [[nodiscard]] bool isMachineDeprecated(const QString &name) const;
    [[nodiscard]] bool hasDevice(const QString &name) const;
    [[nodiscard]] bool hasNetdev(const QString &name) const;
    /// The interface the built-in screen needs (SCR-10).
    [[nodiscard]] bool hasDbusDisplay() const;

    /// Sound can be played through PipeWire.
    [[nodiscard]] bool hasPipeWire() const;

    /// The newest versioned machine type of this chipset that is not deprecated, or empty.
    [[nodiscard]] QString newestMachine(Chipset chipset) const;

    [[nodiscard]] QByteArray toJson() const;
    [[nodiscard]] static Result<QemuInfo> fromJson(const QByteArray &data);
};

namespace QemuProbe
{

/// Oldest QEMU the application supports.
[[nodiscard]] QVersionNumber minimumVersion();

/// Starts QEMU without a guest and asks it what it offers.
[[nodiscard]] Result<QemuInfo> run(const QString &binary);

/// As run(), but reuses the stored result while the binary is unchanged (PRB-2).
[[nodiscard]] Result<QemuInfo> cached(const QString &binary);

/// Parses the list printed by `-netdev help`, `-display help` or `-audiodev help`.
[[nodiscard]] QStringList parseHelpList(const QByteArray &text);
/// The functions of Hyper-V that are on in the answer to query-cpu-model-expansion.
[[nodiscard]] QStringList readHypervFunctions(const QJsonValue &answer);
/// The processor functions in what `-cpu help` prints, in order and each once.
[[nodiscard]] QStringList parseCpuFunctions(const QByteArray &text);

} // namespace QemuProbe

} // namespace PlasmaVm
