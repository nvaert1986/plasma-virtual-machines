// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "osinfo/oslist.h"
#include "util/result.h"

#include <QByteArray>
#include <QList>
#include <QString>

class QIODevice;

namespace PlasmaVm
{

/// A router or firewall that is there as a ready system for a virtual machine (APL-1).
struct Appliance {
    /// How it can get its first configuration (APL-2).
    enum class FirstConfig {
        None,
        /// From a disc that FortiOS reads when it starts for the first time.
        FortiGate,
    };
    OsEntry os;
    /// Two sides of a network at least.
    int nics = 2;
    FirstConfig firstConfig = FirstConfig::None;
    /// Its images have cloud-init and a QEMU guest agent.
    bool isCloudImage = false;
    /// What the user has to know about the installation and the first configuration.
    QString note;
};

/// What a FortiGate-VM reads at its first start.
struct FortiGateStart {
    /// Commands of FortiOS, as in a backup of a configuration.
    QByteArray config;
    /// The content of a `.lic` file. Empty for a trial.
    QByteArray licence;

    [[nodiscard]] Status check() const;
    [[nodiscard]] Result<QByteArray> disc() const;
};

namespace Appliances
{

[[nodiscard]] const QList<Appliance> &all();
/// Nothing for another system.
[[nodiscard]] const Appliance *find(const QString &osId);

/// The appliance that an ISO file installs, by the name of the disc. Empty when it is none of them.
[[nodiscard]] QString detect(const QString &isoPath);
[[nodiscard]] QString detect(QIODevice *device);

} // namespace Appliances

} // namespace PlasmaVm
