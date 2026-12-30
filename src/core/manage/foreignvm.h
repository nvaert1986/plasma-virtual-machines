// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "util/result.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

namespace PlasmaVm
{

class HyperVTree;

/// A virtual machine as another program describes it (COPY-6). Everything in it is untrusted.
struct ForeignVm {
    enum class Program {
        VirtualBox,
        VMware,
        HyperV
    };
    struct Disk {
        /// The connection as the other program calls it, such as `AHCI` or `LsiLogic`.
        QString controller;
        int port = 0;
        int device = 0;
        /// As the description names it. In an OVF file it is a name in the same folder.
        QString file;

        friend bool operator==(const Disk &, const Disk &) = default;
    };
    enum class Link {
        None,
        Nat,
        Bridged,
        Internal,
        HostOnly,
        NatNetwork,
        Other
    };
    struct Nic {
        /// As the other program calls it, such as `82540EM`.
        QString type;
        /// Twelve hexadecimal digits, or empty.
        QString mac;
        bool cable = true;
        Link link = Link::None;
        /// Name of the interface or the network.
        QString network;
        /// The port of its switch has a VLAN. Which one cannot be told.
        bool hasVlan = false;
        QList<PortForward> forwards;

        friend bool operator==(const Nic &, const Nic &) = default;
    };

    /// For an OVF or OVA file of another program it says VirtualBox.
    Program program = Program::VirtualBox;
    QString name;
    QString description;
    /// Such as `Debian_64`.
    QString osType;
    int cpus = 1;
    qint64 memoryMiB = 0;
    /// The files do not say what is installed.
    bool isSystemGuessed = false;
    bool efi = false;
    bool secureBoot = false;
    bool tpm = false;
    /// The file is of a version of which it is not known where it mentions a TPM.
    bool isTpmUnknown = false;
    bool ich9 = false;
    bool localTime = false;
    int screens = 1;
    /// Such as `HDA`; empty without sound.
    QString sound;
    QList<Disk> disks;
    int cdDrives = 0;
    bool floppy = false;
    int serialPorts = 0;
    QList<Nic> nics;
    QStringList sharedFolders;
    bool hasSnapshots = false;

    friend bool operator==(const ForeignVm &, const ForeignVm &) = default;

    static constexpr qint64 MaxBytes = 16LL * 1024 * 1024;

    /// The settings file of VirtualBox.
    [[nodiscard]] static Result<ForeignVm> fromVirtualBox(const QByteArray &xml);
    /// The description in an OVF or OVA file. What VirtualBox adds to it is used too.
    [[nodiscard]] static Result<ForeignVm> fromOvf(const QByteArray &xml);
    /// The `.vmx` file of VMware (COPY-11). Its disks are named without their folder.
    [[nodiscard]] static Result<ForeignVm> fromVmx(const QByteArray &text);
    /// The settings of Hyper-V (COPY-12). Its disks are named without their folder.
    [[nodiscard]] static Result<ForeignVm> fromHyperV(const HyperVTree &tree);

    /// What VMware calls a system, as it is in our list or as VirtualBox calls it.
    [[nodiscard]] static QString systemOfVmware(const QString &guest);
    /// The last part of a path of Windows or of Linux; empty when that is no name.
    [[nodiscard]] static QString fileName(const QString &path);
};

} // namespace PlasmaVm
