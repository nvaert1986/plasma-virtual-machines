// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/allocator.h"
#include "manage/foreignvm.h"
#include "manage/vmmanager.h"
#include "osinfo/oslist.h"
#include "util/result.h"
#include "util/taskcontrol.h"

#include <QString>
#include <QStringList>

/// Makes a VM from a file: one that this application exported, a `.vbox` file of VirtualBox, an OVF or OVA file, a
/// `.vmx` file of VMware, or the settings of Hyper-V (COPY-6 to COPY-9, COPY-11 to COPY-16). Those files are only read.
namespace PlasmaVm::VmImport
{

/// What an import does, for the user to read first (COPY-7).
struct Preview {
    /// A name that can be used, as close to the original as possible.
    QString name;
    QStringList taken;
    QStringList changed;
    QStringList leftOut;
    /// The file has a group of virtual machines (GRP-1). The name is that of the group.
    bool isGroup = false;
};
/// @p name, or with a number when another VM has it.
[[nodiscard]] QString freeName(const QString &name);
/// @p file can be of any of the kinds.
[[nodiscard]] Result<Preview> inspect(const QString &file);

struct Request {
    QString file;
    /// Empty for the name in the file.
    QString name;
    /// Folder to create the folder of the VM in; empty for the default location.
    QString location;
    /// Another one than KVM is for tests.
    Accel accel = Accel::Kvm;
    /// For a group: the network cards keep their MAC addresses.
    bool keepAddresses = false;
};
/// Returns the folder of the new VM, or of the first one of a group.
[[nodiscard]] Result<QString> run(const Request &request, const TaskControl &control = {});

/// The hardware for a VM of another program. A pure function.
struct Translation {
    NewVmOptions options;
    /// In the order of the disks and cards of the other program.
    QList<DiskBus> disks;
    struct Nic {
        NicModel model = NicModel::VirtioNet;
        VmManager::NicLink link = {};
        QString mac;
        bool cable = true;
        QList<PortForward> forwards;
    };
    QList<Nic> nics;
    int cdDrives = 0;
    int screens = 1;
    Preview preview;
};
[[nodiscard]] Translation translate(const ForeignVm &vm, const QList<OsEntry> &systems);

/// The operating system in our list for a name of VirtualBox, such as `Debian12_64`.
[[nodiscard]] QString systemFor(const QString &osType, const QList<OsEntry> &systems);

/// Turns any text into a name for a VM.
[[nodiscard]] QString usableName(const QString &text);

} // namespace PlasmaVm::VmImport
