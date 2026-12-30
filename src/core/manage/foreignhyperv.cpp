// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "manage/foreignvm.h"
#include "manage/hypervtree.h"

#include <KLocalizedString>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

// The numbers by which Hyper-V knows its kinds of devices.
constexpr auto IdeController = "83f8638b-8dca-4152-9eda-2ca8b33039b4"_L1;
constexpr auto ScsiController = "d422512d-2bf2-4752-809d-7b82b5fcb1b4"_L1;
/// The keys for Secure Boot that Linux systems need.
constexpr auto LinuxKeys = "272e7447-90a4-4563-a4b9-8e4ab00526ce"_L1;
/// The settings of a switch port for VLANs. They are only there when somebody changed them.
constexpr auto VlanSettings = "feature_952c5004-4465-451c-8cb8-fa9ab382b773"_L1;
/// Version 12.0, of Windows Server 2025: the oldest one of which a file with a TPM was seen.
constexpr int KnownTpmVersion = 0x0c00;

Status readDrives(const HyperVTree &tree, const QString &node, const QString &controller, ForeignVm &vm)
{
    const QStringList cards = tree.children(node);
    for (const QString &card : cards) {
        if (!card.startsWith("controller"_L1)) {
            continue;
        }
        const QStringList drives = tree.children(node + u'/' + card);
        for (const QString &drive : drives) {
            const QString place = node + u'/' + card + u'/' + drive;
            const QString type = tree.value(place + u"/type"_s).toUpper();
            const QString path = tree.value(place + u"/pathname"_s);
            if (!drive.startsWith("drive"_L1) || type.isEmpty() || type == "NONE"_L1) {
                continue;
            }
            if (type == "ISO"_L1) {
                ++vm.cdDrives;
            } else if (type != "VHD"_L1) {
                return fail(
                    ErrorCode::WrongState,
                    i18n("The virtual machine uses a disk that is no file (%1), which cannot be imported. Remove it in Hyper-V and export it again.", type));
            } else if (!path.isEmpty()) {
                const QString file = ForeignVm::fileName(path);
                if (file.endsWith(".avhd"_L1, Qt::CaseInsensitive) || file.endsWith(".avhdx"_L1, Qt::CaseInsensitive)) {
                    return fail(ErrorCode::WrongState,
                                i18n("The virtual machine has checkpoints. Delete them in Hyper-V, which merges their disks, and export it again."));
                }
                vm.disks.append({controller, card.sliced(10).toInt(), drive.sliced(5).toInt(), file});
            }
        }
    }
    return {};
}

void readNic(const HyperVTree &tree, const QString &node, ForeignVm &vm)
{
    ForeignVm::Nic nic;
    nic.type = u"Hyper-V"_s;
    nic.mac = tree.value(node + u"/MacAddress"_s).remove(u'-').remove(u':');
    nic.network = tree.value(node + u"/Connection/AltSwitchName"_s);
    if (nic.network.isEmpty()) {
        nic.network = tree.value(node + u"/SwitchName"_s);
    }
    const bool connected = !nic.network.isEmpty() || tree.isTrue(node + u"/IsConnected"_s);
    nic.link = connected ? ForeignVm::Link::Bridged : ForeignVm::Link::None;
    nic.hasVlan = tree.children(node + u"/Connection"_s).contains(VlanSettings);
    vm.nics.append(nic);
}

/// The older network cards of generation 1 are together in one device, with names of their own. It always has four of
/// them, of which only the attached ones exist for the guest.
void readOldNics(const HyperVTree &tree, const QString &node, ForeignVm &vm)
{
    const QStringList cards = tree.children(node);
    for (const QString &card : cards) {
        const QString place = node + u'/' + card;
        if (!card.startsWith("ethernet_card"_L1) || !tree.isTrue(place + u"/is_attached"_s)) {
            continue;
        }
        ForeignVm::Nic nic;
        nic.type = u"Hyper-V"_s;
        nic.mac = tree.value(place + u"/mac_address"_s).remove(u'-').remove(u':');
        nic.network = tree.value(place + u"/connection/altswitchname"_s);
        if (nic.network.isEmpty()) {
            nic.network = tree.value(place + u"/virtual_switch_name"_s);
        }
        const bool connected = !nic.network.isEmpty() || tree.isTrue(place + u"/isconnected"_s);
        nic.link = connected ? ForeignVm::Link::Bridged : ForeignVm::Link::None;
        nic.hasVlan = tree.children(place + u"/connection"_s).contains(VlanSettings);
        vm.nics.append(nic);
    }
}

} // namespace

Result<ForeignVm> ForeignVm::fromHyperV(const HyperVTree &tree)
{
    if (tree.value(u"properties/name"_s).isEmpty() || tree.children(u"manifest"_s).isEmpty()) {
        return fail(ErrorCode::InvalidConfig, i18n("The file does not describe a virtual machine."));
    }
    ForeignVm vm;
    vm.program = Program::HyperV;
    vm.name = tree.value(u"properties/name"_s);
    vm.description = tree.value(u"properties/notes"_s);
    vm.cpus = std::clamp(tree.value(u"settings/processors/count"_s).toInt(), 1, 1024);
    vm.memoryMiB = std::clamp<qint64>(tree.value(u"settings/memory/bank/size"_s).toLongLong(), 0, qint64{1024} * 1024 * 1024);
    // COPY-13. Generation 2 has UEFI and no old devices.
    vm.efi = tree.value(u"properties/subtype"_s) == "1"_L1;
    vm.ich9 = vm.efi;
    vm.localTime = true;
    vm.tpm = vm.efi && tree.isTrue(u"security/settings/tpm_enabled"_s);
    vm.isTpmUnknown = vm.efi && !vm.tpm && tree.value(u"properties/version"_s).toInt() < KnownTpmVersion;
    // It does not say what is installed. This is what it mostly is; the keys of Secure Boot can tell otherwise.
    vm.osType = u"windows"_s;
    vm.isSystemGuessed = true;

    const QStringList manifest = tree.children(u"manifest"_s);
    for (const QString &entry : manifest) {
        const QString device = tree.value(u"manifest/%1/device"_s.arg(entry)).toLower();
        const QString node = u'_' + tree.value(u"manifest/%1/instance"_s.arg(entry)).toLower() + u'_';
        if (device == IdeController || device == ScsiController) {
            if (const Status drives = readDrives(tree, node, device == IdeController ? u"Hyper-V IDE"_s : u"Hyper-V SCSI"_s, vm); !drives) {
                return fail(drives.error());
            }
        } else if (!tree.value(node + u"/MacAddress"_s).isEmpty()) {
            readNic(tree, node, vm);
        } else {
            readOldNics(tree, node, vm);
        }
        if (vm.efi && tree.isTrue(node + u"/secure_boot_enabled"_s)) {
            vm.secureBoot = true;
            if (tree.value(node + u"/secure_boot_template_id"_s).toLower() == LinuxKeys) {
                vm.osType = u"linux"_s;
                vm.localTime = false;
            }
        }
    }
    if (vm.disks.size() > 256 || vm.nics.size() > 256) {
        return fail(ErrorCode::InvalidConfig, i18n("The description of the virtual machine cannot be read."));
    }
    return vm;
}

} // namespace PlasmaVm
