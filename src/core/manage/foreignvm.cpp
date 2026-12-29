// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "manage/foreignvm.h"

#include <KLocalizedString>

#include <QHash>
#include <QHostAddress>
#include <QXmlStreamReader>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr int MaxDepth = 64;
constexpr qsizetype MaxEntries = 256;
constexpr qsizetype MaxTextLength = 4000;

QString attribute(const QXmlStreamReader &xml, QLatin1StringView name)
{
    // By the name alone: OVF has them with a namespace, VirtualBox without.
    const QXmlStreamAttributes attributes = xml.attributes();
    for (const QXmlStreamAttribute &entry : attributes) {
        if (entry.name() == name) {
            return entry.value().toString().left(MaxTextLength);
        }
    }
    return {};
}

int number(const QXmlStreamReader &xml, QLatin1StringView name, int otherwise)
{
    bool ok = false;
    const int value = attribute(xml, name).toInt(&ok);
    return ok && value >= 0 ? value : otherwise;
}

bool isOn(const QXmlStreamReader &xml, QLatin1StringView name, bool otherwise)
{
    const QString value = attribute(xml, name);
    return value.isEmpty() ? otherwise : value == "true"_L1 || value == "1"_L1;
}

QString text(QXmlStreamReader &xml)
{
    return xml.readElementText(QXmlStreamReader::SkipChildElements).trimmed().left(MaxTextLength);
}

/// Goes to the first element. A document type is refused: it can define entities.
Status openDocument(QXmlStreamReader &xml, QLatin1StringView root)
{
    while (!xml.atEnd()) {
        const QXmlStreamReader::TokenType token = xml.readNext();
        if (token == QXmlStreamReader::DTD) {
            break;
        }
        if (token == QXmlStreamReader::StartElement) {
            if (xml.name() == root) {
                return {};
            }
            break;
        }
    }
    return fail(ErrorCode::InvalidConfig, i18n("The file does not describe a virtual machine."));
}

Status closeDocument(const QXmlStreamReader &xml, const ForeignVm &vm)
{
    if (xml.hasError()) {
        return fail(ErrorCode::InvalidConfig,
                    i18n("The description of the virtual machine cannot be read."),
                    {i18n("Line %1: %2", xml.lineNumber(), xml.errorString())});
    }
    if (vm.disks.size() > MaxEntries || vm.nics.size() > MaxEntries || vm.sharedFolders.size() > MaxEntries) {
        return fail(ErrorCode::InvalidConfig, i18n("The description of the virtual machine cannot be read."));
    }
    return {};
}

/// The settings of VirtualBox, which an OVF file of it has too.
class MachineReader
{
public:
    explicit MachineReader(QXmlStreamReader &xml, ForeignVm &vm)
        : m_xml(xml)
        , m_vm(vm)
    {
    }

    /// The reader is at the element `Machine`.
    void read()
    {
        m_vm.name = attribute(m_xml, "name"_L1);
        m_vm.osType = attribute(m_xml, "OSType"_L1);
        m_vm.hasSnapshots = !attribute(m_xml, "currentSnapshot"_L1).isEmpty();
        m_savedState = !attribute(m_xml, "stateFile"_L1).isEmpty();
        m_encrypted = !attribute(m_xml, "keyId"_L1).isEmpty();
        while (m_xml.readNextStartElement()) {
            const QStringView name = m_xml.name();
            if (name == "Description"_L1) {
                m_vm.description = text(m_xml);
            } else if (name == "MediaRegistry"_L1) {
                readMedia(0);
            } else if (name == "Hardware"_L1) {
                readHardware();
            } else if (name == "StorageControllers"_L1) {
                // Older versions have it beside the hardware.
                readControllers();
            } else {
                // A snapshot has hardware of its own, which is not that of now.
                m_xml.skipCurrentElement();
            }
        }
    }

    /// Finds the files of the disks.
    [[nodiscard]] Status finish()
    {
        if (m_savedState) {
            return fail(ErrorCode::WrongState,
                        i18n("The virtual machine has a saved running state, which only VirtualBox can use. Start it there and shut it down."));
        }
        if (m_encrypted) {
            return fail(ErrorCode::WrongState, i18n("The virtual machine is encrypted by VirtualBox. Remove the encryption there first."));
        }
        for (ForeignVm::Disk &disk : m_vm.disks) {
            const Medium medium = m_media.value(disk.file);
            if (medium.location.isEmpty()) {
                return fail(ErrorCode::InvalidConfig,
                            i18n("The description of the virtual machine cannot be read."),
                            {i18n("One of its disks is not in the list of files.")});
            }
            if (medium.isDifference) {
                return fail(ErrorCode::WrongState,
                            i18n("The disk %1 has only the changes since a snapshot. Delete the snapshots in VirtualBox, which merges them, or export the "
                                 "virtual machine there as OVA. Then import it again.",
                                 medium.location));
            }
            disk.file = medium.location;
        }
        return {};
    }

private:
    struct Medium {
        QString location;
        bool isDifference = false;
    };

    void readMedia(int depth)
    {
        while (m_xml.readNextStartElement()) {
            if (depth >= MaxDepth) {
                m_xml.raiseError(i18n("too many levels"));
                return;
            }
            if (m_xml.name() == "HardDisk"_L1) {
                m_media.insert(attribute(m_xml, "uuid"_L1), Medium{attribute(m_xml, "location"_L1), depth > 1});
                readMedia(depth + 1);
            } else if (m_xml.name() == "HardDisks"_L1 && depth == 0) {
                readMedia(1);
            } else {
                m_xml.skipCurrentElement();
            }
        }
    }

    void readHardware()
    {
        while (m_xml.readNextStartElement()) {
            const QStringView name = m_xml.name();
            if (name == "CPU"_L1) {
                m_vm.cpus = number(m_xml, "count"_L1, 1);
            } else if (name == "Memory"_L1) {
                m_vm.memoryMiB = number(m_xml, "RAMSize"_L1, 0);
            } else if (name == "Firmware"_L1) {
                m_vm.efi = attribute(m_xml, "type"_L1).startsWith("EFI"_L1);
            } else if (name == "Chipset"_L1) {
                m_vm.ich9 = attribute(m_xml, "type"_L1) == "ICH9"_L1;
            } else if (name == "TrustedPlatformModule"_L1) {
                m_vm.tpm = attribute(m_xml, "type"_L1).startsWith('v'_L1);
            } else if (name == "Display"_L1) {
                m_vm.screens = number(m_xml, "monitorCount"_L1, 1);
            } else if (name == "RTC"_L1) {
                m_vm.localTime = attribute(m_xml, "localOrUTC"_L1) == "local"_L1;
            } else if (name == "AudioAdapter"_L1) {
                const QString controller = attribute(m_xml, "controller"_L1);
                m_vm.sound = isOn(m_xml, "enabled"_L1, true) ? (controller.isEmpty() ? u"AC97"_s : controller) : QString();
            } else if (name == "Network"_L1) {
                readNetwork();
                continue;
            } else if (name == "SharedFolders"_L1) {
                while (m_xml.readNextStartElement()) {
                    m_vm.sharedFolders.append(attribute(m_xml, "hostPath"_L1));
                    m_xml.skipCurrentElement();
                }
                continue;
            } else if (name == "UART"_L1) {
                while (m_xml.readNextStartElement()) {
                    m_vm.serialPorts += isOn(m_xml, "enabled"_L1, false) ? 1 : 0;
                    m_xml.skipCurrentElement();
                }
                continue;
            } else if (name == "BIOS"_L1) {
                while (m_xml.readNextStartElement()) {
                    if (m_xml.name() == "TrustedPlatformModule"_L1) {
                        m_vm.tpm = attribute(m_xml, "type"_L1).startsWith('v'_L1);
                    }
                    m_xml.skipCurrentElement();
                }
                continue;
            } else if (name == "StorageControllers"_L1) {
                readControllers();
                continue;
            }
            m_xml.skipCurrentElement();
        }
    }

    void readNetwork()
    {
        while (m_xml.readNextStartElement()) {
            if (m_xml.name() != "Adapter"_L1 || !isOn(m_xml, "enabled"_L1, true)) {
                m_xml.skipCurrentElement();
                continue;
            }
            ForeignVm::Nic nic;
            nic.type = attribute(m_xml, "type"_L1);
            nic.mac = attribute(m_xml, "MACAddress"_L1);
            nic.cable = isOn(m_xml, "cable"_L1, true);
            while (m_xml.readNextStartElement()) {
                const QStringView mode = m_xml.name();
                nic.network = attribute(m_xml, "name"_L1);
                if (mode == "NAT"_L1) {
                    nic.link = ForeignVm::Link::Nat;
                    readForwards(nic);
                    continue;
                }
                if (mode == "BridgedInterface"_L1) {
                    nic.link = ForeignVm::Link::Bridged;
                } else if (mode == "InternalNetwork"_L1) {
                    nic.link = ForeignVm::Link::Internal;
                } else if (mode == "HostOnlyInterface"_L1 || mode == "HostOnlyNetwork"_L1) {
                    nic.link = ForeignVm::Link::HostOnly;
                } else if (mode == "NATNetwork"_L1) {
                    nic.link = ForeignVm::Link::NatNetwork;
                } else if (mode == "GenericInterface"_L1 || mode == "CloudNetwork"_L1) {
                    nic.link = ForeignVm::Link::Other;
                }
                // The others are what the card had before, such as DisabledModes.
                m_xml.skipCurrentElement();
            }
            m_vm.nics.append(nic);
        }
    }

    void readForwards(ForeignVm::Nic &nic)
    {
        while (m_xml.readNextStartElement()) {
            if (m_xml.name() == "Forwarding"_L1) {
                PortForward forward;
                forward.protocol = attribute(m_xml, "proto"_L1) == "0"_L1 ? ForwardProtocol::Udp : ForwardProtocol::Tcp;
                forward.hostPort = number(m_xml, "hostport"_L1, 0);
                forward.guestPort = number(m_xml, "guestport"_L1, 0);
                // Without an address VirtualBox listens on all of them.
                const QHostAddress address(attribute(m_xml, "hostip"_L1));
                forward.hostAddress = address.isNull() ? u"0.0.0.0"_s : address.toString();
                nic.forwards.append(forward);
            }
            m_xml.skipCurrentElement();
        }
    }

    void readControllers()
    {
        while (m_xml.readNextStartElement()) {
            const QString type = attribute(m_xml, "type"_L1);
            while (m_xml.readNextStartElement()) {
                const QString kind = attribute(m_xml, "type"_L1);
                ForeignVm::Disk disk{type, number(m_xml, "port"_L1, 0), number(m_xml, "device"_L1, 0), {}};
                while (m_xml.readNextStartElement()) {
                    if (m_xml.name() == "Image"_L1) {
                        disk.file = attribute(m_xml, "uuid"_L1);
                    }
                    m_xml.skipCurrentElement();
                }
                if (kind == "HardDisk"_L1) {
                    m_vm.disks.append(disk);
                } else if (kind == "DVD"_L1) {
                    ++m_vm.cdDrives;
                } else if (kind == "Floppy"_L1) {
                    m_vm.floppy = true;
                }
            }
        }
    }

    QXmlStreamReader &m_xml;
    ForeignVm &m_vm;
    QHash<QString, Medium> m_media;
    bool m_savedState = false;
    bool m_encrypted = false;
};

/// One device in the list of an OVF file.
struct Item {
    QString id;
    QString parent;
    QString subType;
    QString connection;
    QString resource;
    QString units;
    int type = 0;
    int place = 0;
    qint64 quantity = 0;
};

// The numbers for the kinds of devices, from the CIM standard.
constexpr int CpuType = 3;
constexpr int MemoryType = 4;
constexpr int IdeType = 5;
constexpr int ScsiType = 6;
constexpr int NetworkType = 10;
constexpr int FloppyType = 14;
constexpr int CdType = 15;
constexpr int DvdType = 16;
constexpr int DiskType = 17;
constexpr int OtherStorageType = 20;
constexpr int SoundType = 35;

Item readItem(QXmlStreamReader &xml)
{
    Item item;
    while (xml.readNextStartElement()) {
        const QString name = xml.name().toString();
        const QString value = text(xml);
        if (name == "InstanceID"_L1 || name == "InstanceId"_L1) {
            item.id = value;
        } else if (name == "Parent"_L1) {
            item.parent = value;
        } else if (name == "ResourceType"_L1) {
            item.type = value.toInt();
        } else if (name == "ResourceSubType"_L1) {
            item.subType = value;
        } else if (name == "Connection"_L1) {
            item.connection = value;
        } else if (name == "HostResource"_L1) {
            item.resource = value;
        } else if (name == "AllocationUnits"_L1) {
            item.units = value;
        } else if (name == "VirtualQuantity"_L1) {
            item.quantity = std::max<qint64>(value.toLongLong(), 0);
        } else if (name == "AddressOnParent"_L1) {
            item.place = std::max(value.toInt(), 0);
        }
    }
    return item;
}

/// The memory in MiB. The unit is mostly that, in one of several ways to write it.
qint64 memoryOf(const Item &item)
{
    if (item.units.contains("2^30"_L1) || item.units.contains("Giga"_L1, Qt::CaseInsensitive)) {
        return std::min<qint64>(item.quantity, 1048576) * 1024;
    }
    if (item.units.contains("2^10"_L1) || item.units.contains("Kilo"_L1, Qt::CaseInsensitive)) {
        return item.quantity / 1024;
    }
    return item.units.isEmpty() || item.units.contains("2^20"_L1) || item.units.contains("Mega"_L1, Qt::CaseInsensitive) || item.units == "MB"_L1
        ? item.quantity
        : item.quantity / (1024LL * 1024);
}

QString controllerName(const Item &item)
{
    if (item.type == IdeType) {
        return u"PIIX4"_s;
    }
    if (item.type == ScsiType) {
        return item.subType.contains("sas"_L1, Qt::CaseInsensitive)        ? u"LsiLogicSas"_s
            : item.subType.contains("virtio"_L1, Qt::CaseInsensitive)      ? u"VirtioSCSI"_s
            : item.subType.contains("VirtualSCSI"_L1, Qt::CaseInsensitive) ? u"PVSCSI"_s
            : item.subType.contains("bus"_L1, Qt::CaseInsensitive)         ? u"BusLogic"_s
                                                                           : u"LsiLogic"_s;
    }
    return item.subType.contains("nvm"_L1, Qt::CaseInsensitive) ? u"NVMe"_s : u"AHCI"_s;
}

/// Reads an OVF file.
class OvfReader
{
public:
    OvfReader(QXmlStreamReader &xml, ForeignVm &vm)
        : m_xml(xml)
        , m_vm(vm)
    {
    }

    /// The reader is at the element `Envelope`.
    [[nodiscard]] Status read()
    {
        while (m_xml.readNextStartElement()) {
            const QStringView name = m_xml.name();
            if (name == "References"_L1) {
                while (m_xml.readNextStartElement()) {
                    m_files.insert(attribute(m_xml, "id"_L1), attribute(m_xml, "href"_L1));
                    m_compressed = m_compressed || !attribute(m_xml, "compression"_L1).isEmpty();
                    m_split = m_split || !attribute(m_xml, "chunkSize"_L1).isEmpty();
                    m_xml.skipCurrentElement();
                }
            } else if (name == "DiskSection"_L1) {
                while (m_xml.readNextStartElement()) {
                    m_disks.insert(attribute(m_xml, "diskId"_L1), attribute(m_xml, "fileRef"_L1));
                    m_xml.skipCurrentElement();
                }
            } else if (name == "VirtualSystem"_L1) {
                ++m_systems;
                readSystem();
            } else if (name == "VirtualSystemCollection"_L1) {
                m_systems = 2;
                m_xml.skipCurrentElement();
            } else {
                m_xml.skipCurrentElement();
            }
        }
        if (m_xml.hasError()) {
            return {};
        }
        if (m_systems != 1) {
            return fail(ErrorCode::Usage, i18n("The file has several virtual machines. Export them one by one."));
        }
        if (m_compressed || m_split) {
            return fail(ErrorCode::Usage,
                        i18n("The disks in the file are compressed or split in a way that is not supported. Export the virtual machine again without that."));
        }
        return useItems();
    }

private:
    void readSystem()
    {
        m_vm.name = attribute(m_xml, "id"_L1);
        while (m_xml.readNextStartElement()) {
            const QStringView name = m_xml.name();
            if (name == "Name"_L1) {
                if (const QString given = text(m_xml); !given.isEmpty()) {
                    m_vm.name = given;
                }
            } else if (name == "AnnotationSection"_L1) {
                while (m_xml.readNextStartElement()) {
                    if (m_xml.name() == "Annotation"_L1) {
                        m_vm.description = text(m_xml);
                    } else {
                        m_xml.skipCurrentElement();
                    }
                }
            } else if (name == "OperatingSystemSection"_L1) {
                const QString type = attribute(m_xml, "osType"_L1);
                while (m_xml.readNextStartElement()) {
                    const bool isType = m_xml.name() == "OSType"_L1 || (m_xml.name() == "Description"_L1 && m_vm.osType.isEmpty());
                    if (const QString value = text(m_xml); isType) {
                        m_vm.osType = value;
                    }
                }
                if (type.endsWith("Guest"_L1)) {
                    // VMware says it in a way that is made for programs.
                    m_vm.program = ForeignVm::Program::VMware;
                    m_vm.osType = ForeignVm::systemOfVmware(type);
                    m_vm.localTime = m_vm.osType.startsWith("win"_L1);
                }
                m_vm.osType = m_vm.osType.isEmpty() ? type : m_vm.osType;
            } else if (name == "VirtualHardwareSection"_L1) {
                while (m_xml.readNextStartElement()) {
                    const QStringView entry = m_xml.name();
                    if (entry == "Item"_L1 || entry == "StorageItem"_L1 || entry == "EthernetPortItem"_L1) {
                        m_items.append(readItem(m_xml));
                    } else if (entry == "Config"_L1 && attribute(m_xml, "key"_L1) == "firmware"_L1) {
                        m_vm.efi = attribute(m_xml, "value"_L1) == "efi"_L1;
                        m_vm.ich9 = m_vm.efi;
                        m_xml.skipCurrentElement();
                    } else if (entry == "Config"_L1 && attribute(m_xml, "key"_L1) == "bootOptions.efiSecureBootEnabled"_L1) {
                        m_vm.secureBoot = isOn(m_xml, "value"_L1, false);
                        m_xml.skipCurrentElement();
                    } else {
                        m_xml.skipCurrentElement();
                    }
                }
            } else if (name == "Machine"_L1) {
                // The settings of VirtualBox itself, which say more than the rest.
                MachineReader(m_xml, m_machine).read();
                m_hasMachine = true;
            } else {
                m_xml.skipCurrentElement();
            }
        }
    }

    [[nodiscard]] Status useItems()
    {
        QHash<QString, Item> controllers;
        for (const Item &item : std::as_const(m_items)) {
            if (item.type == IdeType || item.type == ScsiType || item.type == OtherStorageType) {
                controllers.insert(item.id, item);
            }
        }
        for (const Item &item : std::as_const(m_items)) {
            const Item controller = controllers.value(item.parent);
            switch (item.type) {
            case CpuType:
                m_vm.cpus = static_cast<int>(std::clamp<qint64>(item.quantity, 1, 100000));
                break;
            case MemoryType:
                m_vm.memoryMiB = memoryOf(item);
                break;
            case CdType:
            case DvdType:
                ++m_vm.cdDrives;
                break;
            case FloppyType:
                m_vm.floppy = true;
                break;
            case SoundType:
                m_vm.sound = item.subType.contains("hda"_L1, Qt::CaseInsensitive) ? u"HDA"_s : u"AC97"_s;
                break;
            case NetworkType: {
                ForeignVm::Nic nic;
                nic.type = item.subType;
                nic.network = item.connection;
                nic.link = item.connection.startsWith("NAT"_L1, Qt::CaseInsensitive)   ? ForeignVm::Link::Nat
                    : item.connection.compare("hostonly"_L1, Qt::CaseInsensitive) == 0 ? ForeignVm::Link::HostOnly
                                                                                       : ForeignVm::Link::Bridged;
                m_vm.nics.append(nic);
                break;
            }
            case DiskType: {
                const QString id = item.resource.section(u'/', -1);
                const QString file = m_files.value(m_disks.value(id, id));
                if (file.isEmpty()) {
                    return fail(ErrorCode::InvalidConfig,
                                i18n("The description of the virtual machine cannot be read."),
                                {i18n("One of its disks is not in the list of files.")});
                }
                // A name with a folder or a web address would take a file from elsewhere.
                if (file.contains(u'/') || file.contains(u'\\') || file.startsWith(u'.')) {
                    return fail(ErrorCode::Usage, i18n("The file \"%1\" of a disk is not next to the description.", file));
                }
                m_vm.disks.append(ForeignVm::Disk{controllerName(controller), item.place, 0, file});
                break;
            }
            default:
                break;
            }
        }
        m_vm.secureBoot = m_vm.secureBoot && m_vm.efi;
        if (m_hasMachine) {
            // The names, sizes and disks are those of the OVF part.
            m_vm.osType = m_machine.osType.isEmpty() ? m_vm.osType : m_machine.osType;
            m_vm.efi = m_machine.efi;
            m_vm.tpm = m_machine.tpm;
            m_vm.ich9 = m_machine.ich9;
            m_vm.localTime = m_machine.localTime;
            m_vm.screens = m_machine.screens;
            m_vm.sound = m_machine.sound;
            m_vm.nics = m_machine.nics;
            m_vm.serialPorts = m_machine.serialPorts;
            m_vm.sharedFolders = m_machine.sharedFolders;
        }
        return {};
    }

    QXmlStreamReader &m_xml;
    ForeignVm &m_vm;
    ForeignVm m_machine;
    QHash<QString, QString> m_files;
    QHash<QString, QString> m_disks;
    QList<Item> m_items;
    int m_systems = 0;
    bool m_compressed = false;
    bool m_split = false;
    bool m_hasMachine = false;
};

} // namespace

Result<ForeignVm> ForeignVm::fromVirtualBox(const QByteArray &data)
{
    ForeignVm vm;
    QXmlStreamReader xml(data);
    if (const Status opened = openDocument(xml, "VirtualBox"_L1); !opened) {
        return fail(opened.error());
    }
    MachineReader reader(xml, vm);
    bool found = false;
    while (xml.readNextStartElement()) {
        if (xml.name() == "Machine"_L1 && !found) {
            reader.read();
            found = true;
        } else if (xml.name() == "MachineEncrypted"_L1) {
            return fail(ErrorCode::WrongState, i18n("The virtual machine is encrypted by VirtualBox. Remove the encryption there first."));
        } else {
            xml.skipCurrentElement();
        }
    }
    if (const Status closed = closeDocument(xml, vm); !closed) {
        return fail(closed.error());
    }
    if (!found) {
        return fail(ErrorCode::InvalidConfig, i18n("The file does not describe a virtual machine."));
    }
    if (const Status finished = reader.finish(); !finished) {
        return fail(finished.error());
    }
    return vm;
}

Result<ForeignVm> ForeignVm::fromOvf(const QByteArray &data)
{
    ForeignVm vm;
    QXmlStreamReader xml(data);
    if (const Status opened = openDocument(xml, "Envelope"_L1); !opened) {
        return fail(opened.error());
    }
    const Status read = OvfReader(xml, vm).read();
    if (const Status closed = closeDocument(xml, vm); !closed) {
        return fail(closed.error());
    }
    if (!read) {
        return fail(read.error());
    }
    return vm;
}

} // namespace PlasmaVm
