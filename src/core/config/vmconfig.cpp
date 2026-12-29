// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config/vmconfig.h"

#include "config/hardware.h"
#include "keyboard/keyboardlayouts.h"
#include "switch/portsettings.h"
#include "util/fileio.h"

#include <KLocalizedString>

#include <QDir>
#include <QHash>
#include <QHostAddress>
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <array>
#include <bit>
#include <limits>
#include <span>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

// ---------------------------------------------------------------------------------------
// Enumeration names
//
// The values of format 1 and 2 come first in each list: an older document may only use
// those (see readEnum).
// ---------------------------------------------------------------------------------------

template<typename E>
struct EnumName {
    QLatin1StringView name;
    E value;
};

constexpr std::array<EnumName<Chipset>, 2> ChipsetNames{{{"q35"_L1, Chipset::Q35}, {"i440fx"_L1, Chipset::I440fx}}};
constexpr std::array<EnumName<Accel>, 2> AccelNames{{{"kvm"_L1, Accel::Kvm}, {"tcg"_L1, Accel::Tcg}}};
constexpr std::array<EnumName<Firmware>, 2> FirmwareNames{{{"bios"_L1, Firmware::Bios}, {"uefi"_L1, Firmware::Uefi}}};
constexpr std::array<EnumName<SnapshotSchedule>, 5> SnapshotScheduleNames{{{"off"_L1, SnapshotSchedule::Off},
                                                                           {"start"_L1, SnapshotSchedule::Start},
                                                                           {"hour"_L1, SnapshotSchedule::Hour},
                                                                           {"day"_L1, SnapshotSchedule::Day},
                                                                           {"week"_L1, SnapshotSchedule::Week}}};
constexpr std::array<EnumName<ClockBase>, 2> ClockBaseNames{{{"utc"_L1, ClockBase::Utc}, {"localtime"_L1, ClockBase::LocalTime}}};
constexpr std::array<EnumName<Iommu>, 3> IommuNames{{{"none"_L1, Iommu::None}, {"intel"_L1, Iommu::Intel}, {"virtio"_L1, Iommu::Virtio}}};
constexpr std::array<EnumName<CardSource>, 3> CardSourceNames{
    {{"none"_L1, CardSource::None}, {"reader"_L1, CardSource::Reader}, {"certificates"_L1, CardSource::Certificates}}};
constexpr std::array<EnumName<WatchdogAction>, 4> WatchdogActionNames{{{"reset"_L1, WatchdogAction::Reset},
                                                                       {"poweroff"_L1, WatchdogAction::PowerOff},
                                                                       {"pause"_L1, WatchdogAction::Pause},
                                                                       {"report"_L1, WatchdogAction::Report}}};
constexpr std::array<EnumName<CpuModel>, 29> CpuModelNames{{
    {"host"_L1, CpuModel::Host},
    {"max"_L1, CpuModel::Max},
    {"486"_L1, CpuModel::I486},
    {"pentium"_L1, CpuModel::Pentium},
    {"pentium3"_L1, CpuModel::Pentium3},
    {"core2duo"_L1, CpuModel::Core2Duo},
    {"GraniteRapids"_L1, CpuModel::GraniteRapids},
    {"SierraForest"_L1, CpuModel::SierraForest},
    {"SapphireRapids"_L1, CpuModel::SapphireRapids},
    {"Icelake-Server-noTSX"_L1, CpuModel::IcelakeServer},
    {"Cooperlake"_L1, CpuModel::Cooperlake},
    {"Cascadelake-Server-noTSX"_L1, CpuModel::CascadelakeServer},
    {"Skylake-Server-noTSX-IBRS"_L1, CpuModel::SkylakeServer},
    {"Skylake-Client-noTSX-IBRS"_L1, CpuModel::SkylakeClient},
    {"Broadwell-noTSX-IBRS"_L1, CpuModel::Broadwell},
    {"Haswell-noTSX-IBRS"_L1, CpuModel::Haswell},
    {"IvyBridge-IBRS"_L1, CpuModel::IvyBridge},
    {"SandyBridge-IBRS"_L1, CpuModel::SandyBridge},
    {"Westmere-IBRS"_L1, CpuModel::Westmere},
    {"Nehalem-IBRS"_L1, CpuModel::Nehalem},
    {"Penryn"_L1, CpuModel::Penryn},
    {"EPYC-Genoa"_L1, CpuModel::EpycGenoa},
    {"EPYC-Milan"_L1, CpuModel::EpycMilan},
    {"EPYC-Rome"_L1, CpuModel::EpycRome},
    {"EPYC"_L1, CpuModel::Epyc},
    {"Opteron_G5"_L1, CpuModel::OpteronG5},
    {"Opteron_G4"_L1, CpuModel::OpteronG4},
    {"Opteron_G3"_L1, CpuModel::OpteronG3},
    {"kvm64"_L1, CpuModel::Kvm64},
}};
constexpr std::array<EnumName<DiskBus>, 10> DiskBusNames{{{"virtio-blk"_L1, DiskBus::VirtioBlk},
                                                          {"virtio-scsi"_L1, DiskBus::VirtioScsi},
                                                          {"sata"_L1, DiskBus::Sata},
                                                          {"nvme"_L1, DiskBus::Nvme},
                                                          {"ide"_L1, DiskBus::Ide},
                                                          {"lsi-sas"_L1, DiskBus::LsiSas},
                                                          {"lsi53c895a"_L1, DiskBus::Lsi53c895a},
                                                          {"megasas"_L1, DiskBus::MegaSas},
                                                          {"pvscsi"_L1, DiskBus::Pvscsi},
                                                          {"usb"_L1, DiskBus::Usb}}};
constexpr std::array<EnumName<DiskFormat>, 2> DiskFormatNames{{{"qcow2"_L1, DiskFormat::Qcow2}, {"raw"_L1, DiskFormat::Raw}}};
constexpr std::array<EnumName<NicModel>, 11> NicModelNames{{{"virtio-net"_L1, NicModel::VirtioNet},
                                                            {"e1000e"_L1, NicModel::E1000e},
                                                            {"e1000"_L1, NicModel::E1000},
                                                            {"rtl8139"_L1, NicModel::Rtl8139},
                                                            {"pcnet"_L1, NicModel::Pcnet},
                                                            {"vmxnet3"_L1, NicModel::Vmxnet3},
                                                            {"ne2000"_L1, NicModel::Ne2000},
                                                            {"igb"_L1, NicModel::Igb},
                                                            {"i82559"_L1, NicModel::I82559},
                                                            {"tulip"_L1, NicModel::Tulip},
                                                            {"ne2000-pci"_L1, NicModel::Ne2000Pci}}};
constexpr std::array<EnumName<NicBackend>, 4> NicBackendNames{
    {{"none"_L1, NicBackend::None}, {"passt"_L1, NicBackend::Passt}, {"bridge"_L1, NicBackend::Bridge}, {"internal"_L1, NicBackend::Internal}}};
constexpr std::array<EnumName<ForwardProtocol>, 2> ForwardProtocolNames{{{"tcp"_L1, ForwardProtocol::Tcp}, {"udp"_L1, ForwardProtocol::Udp}}};
constexpr std::array<EnumName<VideoModel>, 5> VideoModelNames{{{"vga"_L1, VideoModel::Vga},
                                                               {"virtio"_L1, VideoModel::Virtio},
                                                               {"cirrus"_L1, VideoModel::Cirrus},
                                                               {"none"_L1, VideoModel::None},
                                                               {"qxl"_L1, VideoModel::Qxl}}};
constexpr std::array<EnumName<DiskCache>, 5> DiskCacheNames{{{"standard"_L1, DiskCache::Standard},
                                                             {"none"_L1, DiskCache::None},
                                                             {"writethrough"_L1, DiskCache::WriteThrough},
                                                             {"directsync"_L1, DiskCache::DirectSync},
                                                             {"unsafe"_L1, DiskCache::Unsafe}}};
constexpr std::array<EnumName<SoundModel>, 7> SoundModelNames{{{"none"_L1, SoundModel::None},
                                                               {"hda"_L1, SoundModel::Hda},
                                                               {"ac97"_L1, SoundModel::Ac97},
                                                               {"es1370"_L1, SoundModel::Es1370},
                                                               {"sb16"_L1, SoundModel::Sb16},
                                                               {"gus"_L1, SoundModel::Gus},
                                                               {"adlib"_L1, SoundModel::Adlib}}};
constexpr std::array<EnumName<SoundOutput>, 2> SoundOutputNames{{{"off"_L1, SoundOutput::Off}, {"pipewire"_L1, SoundOutput::PipeWire}}};
constexpr std::array<EnumName<UsbController>, 3> UsbControllerNames{
    {{"xhci"_L1, UsbController::Xhci}, {"ehci"_L1, UsbController::Ehci}, {"uhci"_L1, UsbController::Uhci}}};
constexpr std::array<EnumName<UsbMatch>, 2> UsbMatchNames{{{"device"_L1, UsbMatch::Device}, {"port"_L1, UsbMatch::Port}}};
constexpr std::array<EnumName<ShareWay>, 2> ShareWayNames{{{"virtiofs"_L1, ShareWay::Virtiofs}, {"9p"_L1, ShareWay::NineP}}};
constexpr std::array<EnumName<SerialBackend>, 2> SerialBackendNames{{{"socket"_L1, SerialBackend::Socket}, {"host"_L1, SerialBackend::Host}}};

struct DiskLimitName {
    QLatin1StringView name;
    qint64 DiskLimits::*value;
};
constexpr std::array<DiskLimitName, 6> DiskLimitNames{{{"totalKiB"_L1, &DiskLimits::totalKiB},
                                                       {"readKiB"_L1, &DiskLimits::readKiB},
                                                       {"writeKiB"_L1, &DiskLimits::writeKiB},
                                                       {"totalOperations"_L1, &DiskLimits::totalOperations},
                                                       {"readOperations"_L1, &DiskLimits::readOperations},
                                                       {"writeOperations"_L1, &DiskLimits::writeOperations}}};

template<typename E, std::size_t N>
QString enumName(E value, const std::array<EnumName<E>, N> &names)
{
    for (const EnumName<E> &entry : names) {
        if (entry.value == value) {
            return QString(entry.name);
        }
    }
    return {};
}

template<typename E, std::size_t N>
std::optional<E> readEnum(JsonObjectReader &reader, QLatin1StringView key, const std::array<EnumName<E>, N> &names, std::size_t allowedCount = N)
{
    const std::optional<QString> text = reader.readString(key);
    if (!text) {
        return std::nullopt;
    }
    QStringList allowed;
    for (const EnumName<E> &entry : std::span(names).first(std::min(allowedCount, N))) {
        if (*text == entry.name) {
            return entry.value;
        }
        allowed.append(QString(entry.name));
    }
    reader.addIssue(key, i18n("must be one of: %1", allowed.join(u", "_s)));
    return std::nullopt;
}

// ---------------------------------------------------------------------------------------
// Structural parsing
//
// This stage only establishes that every key exists with the right JSON type. All range
// and consistency rules live in VmConfig::validate(), so configurations built in memory
// are held to exactly the same rules as configurations read from disk.
// ---------------------------------------------------------------------------------------

/// The first format with a choice of hardware. Older documents name the only values there were.
constexpr int HardwareFormat = 3;
/// The first format with other networks than NAT, and with serial ports of the computer.
constexpr int NetworkFormat = 4;
/// The first format with several screens.
constexpr int ScreensFormat = 5;
constexpr int NumaFormat = 6;
constexpr int OptionsFormat = 7;
constexpr int AgentsFormat = 8;
constexpr int GrowthFormat = 9;
/// The first format with things of this computer: USB devices, whole disks and folders.
constexpr int ComputerFormat = 10;
constexpr int SpecialistFormat = 11;
/// The first format with more settings for the port of a card than its VLAN.
constexpr int PortFormat = 12;
/// The first format with encrypted and limited disks, and with more hardware.
constexpr int EncryptionFormat = 13;
constexpr int QuickFormat = 14;
constexpr int SleepFormat = 15;
/// Cards of this computer and 3D acceleration.
constexpr int CardsFormat = 16;

/// How many entries of a list of names a document of @p version may use.
std::size_t allowedNames(int version, std::size_t before, int since = HardwareFormat)
{
    return version >= since ? std::numeric_limits<std::size_t>::max() : before;
}

constexpr qint64 IntMin = std::numeric_limits<int>::min();
constexpr qint64 IntMax = std::numeric_limits<int>::max();
constexpr qint64 Int64Exact = 9007199254740992LL;

int readInt(JsonObjectReader &reader, QLatin1StringView key, bool required = true)
{
    return static_cast<int>(reader.readInteger(key, IntMin, IntMax, required).value_or(0));
}

QString indexedPath(const QString &base, qsizetype index)
{
    return base + u'[' + QString::number(index) + u']';
}

template<typename T, typename ParseOne>
QList<T>
readObjectList(JsonObjectReader &parent, QLatin1StringView key, qsizetype maximumItems, QList<ConfigIssue> *issues, ParseOne parseOne, bool required = true)
{
    QList<T> items;
    const std::optional<QJsonArray> array = parent.readArray(key, maximumItems, required);
    if (!array) {
        return items;
    }
    for (qsizetype i = 0; i < array->size(); ++i) {
        const QString path = indexedPath(parent.childPath(key), i);
        const QJsonValue value = array->at(i);
        if (!value.isObject()) {
            issues->append(ConfigIssue{path, i18n("must be an object")});
            continue;
        }
        items.append(parseOne(value.toObject(), path));
    }
    return items;
}

std::optional<PciAddress> readPci(JsonObjectReader &parent, QLatin1StringView key, QList<ConfigIssue> *issues, bool required = true)
{
    const std::optional<QJsonObject> object = parent.readObject(key, required);
    if (!object) {
        return std::nullopt;
    }
    JsonObjectReader reader(*object, parent.childPath(key), issues);
    PciAddress address;
    address.bus = reader.readString("bus"_L1).value_or(QString());
    address.slot = readInt(reader, "slot"_L1);
    address.function = readInt(reader, "function"_L1);
    reader.finish();
    return address;
}

PciPort parsePort(const QJsonObject &object, const QString &path, QList<ConfigIssue> *issues)
{
    JsonObjectReader reader(object, path, issues);
    PciPort port;
    port.id = reader.readString("id"_L1).value_or(QString());
    port.slot = readInt(reader, "slot"_L1);
    port.function = readInt(reader, "function"_L1);
    port.chassis = readInt(reader, "chassis"_L1);
    reader.finish();
    return port;
}

QStringList readStrings(JsonObjectReader &parent, QLatin1StringView key, qsizetype maximumItems, QList<ConfigIssue> *issues)
{
    QStringList texts;
    if (const std::optional<QJsonArray> array = parent.readArray(key, maximumItems)) {
        for (qsizetype i = 0; i < array->size(); ++i) {
            const QJsonValue value = array->at(i);
            if (!value.isString()) {
                issues->append(ConfigIssue{indexedPath(parent.childPath(key), i), i18n("must be a string")});
                continue;
            }
            texts.append(value.toString());
        }
    }
    return texts;
}

MachineConfig parseMachine(JsonObjectReader &root, int version, QList<ConfigIssue> *issues)
{
    MachineConfig machine;
    const std::optional<QJsonObject> object = root.readObject("machine"_L1);
    if (!object) {
        return machine;
    }
    JsonObjectReader reader(*object, root.childPath("machine"_L1), issues);
    machine.chipset = readEnum(reader, "chipset"_L1, ChipsetNames, allowedNames(version, 1)).value_or(Chipset::Q35);
    machine.version = reader.readString("version"_L1).value_or(QString());
    machine.accel = readEnum(reader, "accel"_L1, AccelNames).value_or(Accel::Kvm);
    machine.firmware = readEnum(reader, "firmware"_L1, FirmwareNames, allowedNames(version, 1)).value_or(Firmware::Bios);
    if (version >= HardwareFormat) {
        machine.clock = readEnum(reader, "clock"_L1, ClockBaseNames).value_or(ClockBase::Utc);
        machine.pciBridge = reader.readString("pciBridge"_L1, false);
    }
    if (version >= SpecialistFormat) {
        machine.iommu = readEnum(reader, "iommu"_L1, IommuNames).value_or(Iommu::None);
        if (const std::optional<QString> text = reader.readString("generationId"_L1, false)) {
            const QUuid id = QUuid::fromString(*text);
            if (id.isNull() || id.toString(QUuid::WithoutBraces) != *text) {
                reader.addIssue("generationId"_L1, i18n("must be a UUID"));
            }
            machine.generationId = id;
        }
    }
    machine.pciPorts = readObjectList<PciPort>(reader, "pciPorts"_L1, Limits::MaxPciPorts, issues, [issues](const QJsonObject &item, const QString &path) {
        return parsePort(item, path, issues);
    });
    reader.finish();
    return machine;
}

CpuConfig parseCpu(JsonObjectReader &root, int version, QList<ConfigIssue> *issues)
{
    CpuConfig cpu;
    const std::optional<QJsonObject> object = root.readObject("cpu"_L1);
    if (!object) {
        return cpu;
    }
    JsonObjectReader reader(*object, root.childPath("cpu"_L1), issues);
    cpu.model = readEnum(reader, "model"_L1, CpuModelNames, allowedNames(version, 2)).value_or(CpuModel::Host);
    if (version >= HardwareFormat) {
        cpu.hyperv = reader.readBool("hyperv"_L1).value_or(false);
    }
    cpu.sockets = readInt(reader, "sockets"_L1);
    cpu.cores = readInt(reader, "cores"_L1);
    cpu.threads = readInt(reader, "threads"_L1);
    if (version >= NumaFormat) {
        cpu.numa = reader.readBool("numa"_L1).value_or(false);
    }
    if (version >= GrowthFormat) {
        cpu.inUse = readInt(reader, "inUse"_L1);
    }
    if (version >= SpecialistFormat) {
        cpu.features =
            readObjectList<CpuFeature>(reader, "features"_L1, Limits::MaxCpuFeatures, issues, [issues](const QJsonObject &item, const QString &path) {
                JsonObjectReader feature(item, path, issues);
                CpuFeature parsed;
                parsed.name = feature.readString("name"_L1).value_or(QString());
                parsed.enabled = feature.readBool("enabled"_L1).value_or(false);
                feature.finish();
                return parsed;
            });
    }
    if (version >= EncryptionFormat) {
        cpu.hypervFunctions = readStrings(reader, "hypervFunctions"_L1, Hardware::hypervFunctions().size(), issues);
    }
    reader.finish();
    return cpu;
}

std::optional<UefiConfig> parseUefi(JsonObjectReader &root, QList<ConfigIssue> *issues)
{
    const std::optional<QJsonObject> object = root.readObject("uefi"_L1, false);
    if (!object) {
        return std::nullopt;
    }
    JsonObjectReader reader(*object, root.childPath("uefi"_L1), issues);
    UefiConfig uefi;
    uefi.secureBoot = reader.readBool("secureBoot"_L1).value_or(false);
    uefi.variables = reader.readString("variables"_L1).value_or(QString());
    uefi.format = readEnum(reader, "format"_L1, DiskFormatNames).value_or(DiskFormat::Qcow2);
    uefi.sizeBytes = reader.readInteger("sizeBytes"_L1, -Int64Exact, Int64Exact).value_or(0);
    reader.finish();
    return uefi;
}

TpmConfig parseTpm(JsonObjectReader &root, QList<ConfigIssue> *issues)
{
    TpmConfig tpm;
    if (const std::optional<QJsonObject> object = root.readObject("tpm"_L1)) {
        JsonObjectReader reader(*object, root.childPath("tpm"_L1), issues);
        tpm.enabled = reader.readBool("enabled"_L1).value_or(false);
        reader.finish();
    }
    return tpm;
}

HostShareConfig parseHostShare(JsonObjectReader &root, QList<ConfigIssue> *issues)
{
    HostShareConfig share;
    const std::optional<QJsonObject> object = root.readObject("hostShare"_L1);
    if (!object) {
        return share;
    }
    JsonObjectReader reader(*object, root.childPath("hostShare"_L1), issues);
    share.limitPercent = readInt(reader, "limitPercent"_L1);
    if (const std::optional<QJsonArray> array = reader.readArray("cpus"_L1, Limits::MaxHostCpus)) {
        for (qsizetype i = 0; i < array->size(); ++i) {
            const double number = array->at(i).toDouble(-1);
            // Also what is no whole number.
            if (number < 0 || number >= Limits::MaxHostCpus || number != static_cast<int>(number)) {
                issues->append(ConfigIssue{indexedPath(reader.childPath("cpus"_L1), i), i18n("must be the number of a processor")});
                continue;
            }
            share.cpus.append(static_cast<int>(number));
        }
    }
    reader.finish();
    return share;
}

WatchdogConfig parseWatchdog(JsonObjectReader &root, QList<ConfigIssue> *issues)
{
    WatchdogConfig watchdog;
    if (const std::optional<QJsonObject> object = root.readObject("watchdog"_L1)) {
        JsonObjectReader reader(*object, root.childPath("watchdog"_L1), issues);
        watchdog.enabled = reader.readBool("enabled"_L1).value_or(false);
        watchdog.action = readEnum(reader, "action"_L1, WatchdogActionNames).value_or(WatchdogAction::Reset);
        watchdog.pci = readPci(reader, "pci"_L1, issues, false);
        reader.finish();
    }
    return watchdog;
}

CardConfig parseCard(const QJsonObject &object, const QString &path, QList<ConfigIssue> *issues)
{
    JsonObjectReader reader(object, path, issues);
    CardConfig card;
    card.id = reader.readString("id"_L1).value_or(QString());
    card.address = reader.readString("address"_L1).value_or(QString());
    card.vendorId = reader.readString("vendor"_L1).value_or(QString());
    card.productId = reader.readString("product"_L1).value_or(QString());
    card.name = reader.readString("name"_L1).value_or(QString());
    card.part = reader.readBool("part"_L1).value_or(false);
    if (card.part) {
        card.makeParts = readInt(reader, "makeParts"_L1);
        card.mac = reader.readString("mac"_L1).value_or(QString());
    } else if (const std::optional<QJsonArray> array = reader.readArray("functions"_L1, 8)) {
        for (const auto value : *array) {
            card.functions.append(value.toInt(-1));
        }
    }
    card.pci = readPci(reader, "pci"_L1, issues).value_or(PciAddress{});
    reader.finish();
    return card;
}

/// Settings that came with version 0.13.0. A document without them has none of these devices.
void parseLinks(JsonObjectReader &root, VmConfig &config, QList<ConfigIssue> *issues)
{
    config.spiceScreen = root.readBool("spiceScreen"_L1, false).value_or(false);
    if (const std::optional<QJsonObject> object = root.readObject("vsock"_L1, false)) {
        JsonObjectReader reader(*object, root.childPath("vsock"_L1), issues);
        config.vsock.number = reader.readInteger("number"_L1, 0, Limits::MaxVsockNumber).value_or(0);
        config.vsock.pci = readPci(reader, "pci"_L1, issues, false);
        reader.finish();
    }
    if (const std::optional<QJsonObject> object = root.readObject("memoryBlock"_L1, false)) {
        JsonObjectReader reader(*object, root.childPath("memoryBlock"_L1), issues);
        config.memoryBlock.name = reader.readString("name"_L1).value_or(QString());
        config.memoryBlock.sizeMiB = readInt(reader, "sizeMiB"_L1);
        config.memoryBlock.pci = readPci(reader, "pci"_L1, issues, false);
        reader.finish();
    }
    if (const std::optional<QJsonObject> object = root.readObject("smartcard"_L1, false)) {
        JsonObjectReader reader(*object, root.childPath("smartcard"_L1), issues);
        config.smartcard.source = readEnum(reader, "source"_L1, CardSourceNames).value_or(CardSource::None);
        config.smartcard.folder = reader.readString("folder"_L1).value_or(QString());
        config.smartcard.certificates = readStrings(reader, "certificates"_L1, Limits::CardCertificates, issues);
        config.smartcard.pci = readPci(reader, "pci"_L1, issues, false);
        reader.finish();
    }
}

SmbiosConfig parseSmbios(JsonObjectReader &root, int version, QList<ConfigIssue> *issues)
{
    SmbiosConfig smbios;
    if (const std::optional<QJsonObject> object = root.readObject("smbios"_L1)) {
        JsonObjectReader reader(*object, root.childPath("smbios"_L1), issues);
        const QList<SmbiosField> fields = smbiosFields();
        const auto readGroup = [&](QLatin1StringView group, JsonObjectReader &values) {
            for (const SmbiosField &field : fields) {
                if (field.group == group) {
                    field.text(smbios) = values.readString(field.key).value_or(QString());
                }
            }
        };
        readGroup({}, reader);
        if (version >= EncryptionFormat) {
            for (const QLatin1StringView group : {"firmware"_L1, "board"_L1, "chassis"_L1}) {
                if (const std::optional<QJsonObject> inner = reader.readObject(group)) {
                    JsonObjectReader values(*inner, reader.childPath(group), issues);
                    readGroup(group, values);
                    values.finish();
                }
            }
            smbios.texts = readStrings(reader, "texts"_L1, Limits::MaxSmbiosTexts, issues);
        }
        reader.finish();
    }
    return smbios;
}

MemoryConfig parseMemory(JsonObjectReader &root, int version, QList<ConfigIssue> *issues)
{
    MemoryConfig memory;
    const std::optional<QJsonObject> object = root.readObject("memory"_L1);
    if (!object) {
        return memory;
    }
    JsonObjectReader reader(*object, root.childPath("memory"_L1), issues);
    memory.sizeMiB = reader.readInteger("sizeMiB"_L1, -Int64Exact, Int64Exact).value_or(0);
    if (version >= GrowthFormat) {
        memory.maximumMiB = reader.readInteger("maximumMiB"_L1, -Int64Exact, Int64Exact).value_or(0);
    }
    if (version >= OptionsFormat) {
        memory.balloon = readPci(reader, "balloon"_L1, issues, false);
    }
    reader.finish();
    return memory;
}

DiskConfig parseDisk(const QJsonObject &object, const QString &path, int version, QList<ConfigIssue> *issues)
{
    JsonObjectReader reader(object, path, issues);
    DiskConfig disk;
    disk.id = reader.readString("id"_L1).value_or(QString());
    // Format 3 brought the other connections, and format 10 the last one: USB.
    const std::size_t buses = version >= ComputerFormat ? DiskBusNames.size() : std::min(allowedNames(version, 1), DiskBusNames.size() - 1);
    disk.bus = readEnum(reader, "bus"_L1, DiskBusNames, buses).value_or(DiskBus::VirtioBlk);
    disk.file = reader.readString("file"_L1).value_or(QString());
    disk.format = readEnum(reader, "format"_L1, DiskFormatNames).value_or(DiskFormat::Qcow2);
    disk.readOnly = reader.readBool("readOnly"_L1).value_or(false);
    disk.discard = reader.readBool("discard"_L1).value_or(true);
    if (version >= OptionsFormat) {
        disk.cache = readEnum(reader, "cache"_L1, DiskCacheNames).value_or(DiskCache::Standard);
        disk.ssd = reader.readBool("ssd"_L1).value_or(true);
        disk.ioThread = reader.readBool("ioThread"_L1).value_or(false);
    } else {
        // What the disk was until then.
        disk.ssd = Hardware::ssdByDefault(disk.bus);
    }
    if (const std::optional<qint64> bootIndex = reader.readInteger("bootIndex"_L1, IntMin, IntMax, false)) {
        disk.bootIndex = static_cast<int>(*bootIndex);
    }
    if (Hardware::placeOf(disk.bus) == Hardware::Place::None) {
        disk.unit = readInt(reader, "unit"_L1);
    } else {
        disk.pci = readPci(reader, "pci"_L1, issues).value_or(PciAddress{});
    }
    if (version >= ComputerFormat) {
        if (const std::optional<QJsonObject> identity = reader.readObject("physical"_L1, false)) {
            JsonObjectReader inner(*identity, reader.childPath("physical"_L1), issues);
            disk.physical =
                PhysicalDiskIdentity{inner.readInteger("sizeBytes"_L1, -Int64Exact, Int64Exact).value_or(0), inner.readString("serial"_L1).value_or(QString())};
            inner.finish();
        }
    }
    if (version >= EncryptionFormat) {
        disk.encrypted = reader.readBool("encrypted"_L1).value_or(false);
        if (const std::optional<QJsonObject> limits = reader.readObject("limits"_L1, false)) {
            JsonObjectReader inner(*limits, reader.childPath("limits"_L1), issues);
            for (const DiskLimitName &limit : DiskLimitNames) {
                disk.limits.*limit.value = inner.readInteger(limit.name, -Int64Exact, Int64Exact).value_or(0);
            }
            inner.finish();
        }
    }
    reader.finish();
    return disk;
}

CdromConfig parseCdrom(const QJsonObject &object, const QString &path, QList<ConfigIssue> *issues)
{
    JsonObjectReader reader(object, path, issues);
    CdromConfig cdrom;
    cdrom.id = reader.readString("id"_L1).value_or(QString());
    cdrom.unit = readInt(reader, "unit"_L1);
    cdrom.file = reader.readString("file"_L1).value_or(QString());
    if (const std::optional<qint64> bootIndex = reader.readInteger("bootIndex"_L1, IntMin, IntMax, false)) {
        cdrom.bootIndex = static_cast<int>(*bootIndex);
    }
    reader.finish();
    return cdrom;
}

ScsiCard parseScsiCard(const QJsonObject &object, const QString &path, QList<ConfigIssue> *issues)
{
    JsonObjectReader reader(object, path, issues);
    ScsiCard card;
    card.model = readEnum(reader, "model"_L1, DiskBusNames).value_or(DiskBus::LsiSas);
    card.pci = readPci(reader, "pci"_L1, issues).value_or(PciAddress());
    reader.finish();
    return card;
}

FloppyConfig parseFloppy(const QJsonObject &object, const QString &path, QList<ConfigIssue> *issues)
{
    JsonObjectReader reader(object, path, issues);
    FloppyConfig floppy;
    floppy.id = reader.readString("id"_L1).value_or(QString());
    floppy.unit = readInt(reader, "unit"_L1);
    floppy.file = reader.readString("file"_L1).value_or(QString());
    floppy.readOnly = reader.readBool("readOnly"_L1).value_or(false);
    if (const std::optional<qint64> bootIndex = reader.readInteger("bootIndex"_L1, IntMin, IntMax, false)) {
        floppy.bootIndex = static_cast<int>(*bootIndex);
    }
    reader.finish();
    return floppy;
}

PortForward parseForward(const QJsonObject &object, const QString &path, QList<ConfigIssue> *issues)
{
    JsonObjectReader reader(object, path, issues);
    PortForward forward;
    forward.protocol = readEnum(reader, "protocol"_L1, ForwardProtocolNames).value_or(ForwardProtocol::Tcp);
    forward.hostAddress = reader.readString("hostAddress"_L1).value_or(QString());
    forward.hostPort = readInt(reader, "hostPort"_L1);
    forward.guestPort = readInt(reader, "guestPort"_L1);
    reader.finish();
    return forward;
}

LinkQuality parseQuality(JsonObjectReader &parent, QLatin1StringView key, QList<ConfigIssue> *issues)
{
    LinkQuality quality;
    const std::optional<QJsonObject> object = parent.readObject(key, false);
    if (!object) {
        return quality;
    }
    JsonObjectReader reader(*object, parent.childPath(key), issues);
    const auto read = [&reader](QLatin1StringView name, unsigned max) {
        return static_cast<unsigned>(reader.readInteger(name, 0, max, false).value_or(0));
    };
    quality.delayMs = read("delayMs"_L1, LinkQuality::MaxDelayMs);
    quality.jitterMs = read("jitterMs"_L1, LinkQuality::MaxDelayMs);
    quality.lossPerMille = read("lossPerMille"_L1, LinkQuality::AllLost);
    quality.rateKbit = read("rateKbit"_L1, LinkQuality::MaxRateKbit);
    reader.finish();
    return quality;
}

/// A card has at most one of "vlan", "trunk" and "mirror".
NetworkPort parsePort(JsonObjectReader &backend, int version, QList<ConfigIssue> *issues)
{
    NetworkPort port;
    int uses = 0;
    if (const std::optional<qint64> vlan = backend.readInteger("vlan"_L1, 1, Limits::MaxVlan, false)) {
        port.use = PortUse::Vlan;
        port.vlan = static_cast<int>(*vlan);
        ++uses;
    }
    if (version < PortFormat) {
        return port;
    }
    if (const std::optional<QJsonObject> object = backend.readObject("trunk"_L1, false)) {
        JsonObjectReader trunk(*object, backend.childPath("trunk"_L1), issues);
        port.use = PortUse::Trunk;
        port.trunk = trunk.readString("vlans"_L1).value_or(QString());
        port.vlan = static_cast<int>(trunk.readInteger("untagged"_L1, 1, Limits::MaxVlan, false).value_or(0));
        trunk.finish();
        ++uses;
    }
    if (const std::optional<QJsonObject> object = backend.readObject("mirror"_L1, false)) {
        JsonObjectReader mirror(*object, backend.childPath("mirror"_L1), issues);
        port.use = PortUse::Mirror;
        port.vlan = 0;
        port.mirror.vlan = static_cast<int>(mirror.readInteger("vlan"_L1, 1, Limits::MaxVlan, false).value_or(0));
        port.mirror.vm = QUuid::fromString(mirror.readString("vm"_L1, false).value_or(QString()));
        port.mirror.nic = mirror.readString("nic"_L1, false).value_or(QString());
        mirror.finish();
        ++uses;
    }
    if (uses > 1) {
        issues->append({backend.childPath("mirror"_L1), i18n("a card has only one of vlan, trunk and mirror")});
    }
    port.toGuest = parseQuality(backend, "toGuest"_L1, issues);
    port.fromGuest = parseQuality(backend, "fromGuest"_L1, issues);
    return port;
}

NicConfig parseNic(const QJsonObject &object, const QString &path, int version, QList<ConfigIssue> *issues)
{
    JsonObjectReader reader(object, path, issues);
    NicConfig nic;
    nic.id = reader.readString("id"_L1).value_or(QString());
    nic.model = readEnum(reader, "model"_L1, NicModelNames, std::min(allowedNames(version, 1), allowedNames(version, 7, EncryptionFormat)))
                    .value_or(NicModel::VirtioNet);
    nic.mac = reader.readString("mac"_L1).value_or(QString());
    if (const std::optional<QJsonObject> backendObject = reader.readObject("backend"_L1)) {
        JsonObjectReader backend(*backendObject, reader.childPath("backend"_L1), issues);
        nic.backend = readEnum(backend, "type"_L1, NicBackendNames, allowedNames(version, 2, NetworkFormat)).value_or(NicBackend::None);
        if (nic.backend == NicBackend::Passt) {
            nic.forwards =
                readObjectList<PortForward>(backend, "forwards"_L1, Limits::MaxForwards, issues, [issues](const QJsonObject &item, const QString &itemPath) {
                    return parseForward(item, itemPath, issues);
                });
        } else if (nic.backend == NicBackend::Bridge) {
            nic.bridge = backend.readString("bridge"_L1).value_or(QString());
            if (version >= PortFormat) {
                nic.vhost = backend.readBool("vhost"_L1, false).value_or(true);
            }
        } else if (nic.backend == NicBackend::Internal) {
            nic.network = backend.readString("network"_L1).value_or(QString());
            nic.hostInterface = backend.readString("hostInterface"_L1, false).value_or(QString());
            nic.port = parsePort(backend, version, issues);
        }
        backend.finish();
    }
    if (version >= NetworkFormat) {
        nic.cable = reader.readBool("cable"_L1).value_or(true);
    }
    if (version >= OptionsFormat) {
        nic.mtu = readInt(reader, "mtu"_L1);
    }
    if (Hardware::placeOf(nic.model) != Hardware::Place::None) {
        nic.pci = readPci(reader, "pci"_L1, issues).value_or(PciAddress{});
    }
    reader.finish();
    return nic;
}

SerialConfig parseSerial(const QJsonObject &object, const QString &path, int version, QList<ConfigIssue> *issues)
{
    JsonObjectReader reader(object, path, issues);
    SerialConfig serial;
    serial.id = reader.readString("id"_L1).value_or(QString());
    serial.backend = readEnum(reader, "backend"_L1, SerialBackendNames, allowedNames(version, 1, NetworkFormat)).value_or(SerialBackend::Socket);
    if (serial.backend == SerialBackend::Host) {
        serial.device = reader.readString("device"_L1).value_or(QString());
    }
    serial.log = reader.readBool("log"_L1).value_or(true);
    reader.finish();
    return serial;
}

RngConfig parseRng(JsonObjectReader &root, QList<ConfigIssue> *issues)
{
    RngConfig rng;
    const std::optional<QJsonObject> object = root.readObject("rng"_L1);
    if (!object) {
        return rng;
    }
    JsonObjectReader reader(*object, root.childPath("rng"_L1), issues);
    rng.enabled = reader.readBool("enabled"_L1).value_or(false);
    rng.pci = readPci(reader, "pci"_L1, issues, false);
    reader.finish();
    return rng;
}

GuestAgentConfig parseAgents(JsonObjectReader &root, QList<ConfigIssue> *issues)
{
    GuestAgentConfig agents;
    const std::optional<QJsonObject> object = root.readObject("guestAgents"_L1);
    if (!object) {
        return agents;
    }
    JsonObjectReader reader(*object, root.childPath("guestAgents"_L1), issues);
    agents.spice = reader.readBool("spice"_L1).value_or(false);
    agents.qemu = reader.readBool("qemu"_L1).value_or(false);
    agents.pci = readPci(reader, "pci"_L1, issues, false);
    reader.finish();
    return agents;
}

VideoConfig parseVideo(JsonObjectReader &root, int version, QList<ConfigIssue> *issues)
{
    VideoConfig video;
    const std::optional<QJsonObject> object = root.readObject("video"_L1);
    if (!object) {
        return video;
    }
    JsonObjectReader reader(*object, root.childPath("video"_L1), issues);
    video.model = readEnum(reader,
                           "model"_L1,
                           VideoModelNames,
                           std::min({allowedNames(version, 2), allowedNames(version, 3, OptionsFormat), allowedNames(version, 4, EncryptionFormat)}))
                      .value_or(VideoModel::Vga);
    if (version >= ScreensFormat) {
        video.screens = static_cast<int>(reader.readInteger("screens"_L1, IntMin, IntMax).value_or(1));
    }
    if (version >= CardsFormat) {
        video.acceleration = reader.readBool("acceleration"_L1).value_or(false);
        video.renderCard = reader.readString("renderCard"_L1).value_or(QString());
    }
    reader.finish();
    return video;
}

SoundConfig parseSound(JsonObjectReader &root, int version, QList<ConfigIssue> *issues)
{
    SoundConfig sound;
    if (const std::optional<QJsonObject> object = root.readObject("sound"_L1)) {
        JsonObjectReader reader(*object, root.childPath("sound"_L1), issues);
        sound.model = readEnum(reader, "model"_L1, SoundModelNames, allowedNames(version, 5, EncryptionFormat)).value_or(SoundModel::None);
        sound.output = readEnum(reader, "output"_L1, SoundOutputNames).value_or(SoundOutput::Off);
        if (version >= AgentsFormat) {
            sound.microphone = reader.readBool("microphone"_L1).value_or(false);
        }
        sound.pci = readPci(reader, "pci"_L1, issues, false);
        reader.finish();
    }
    return sound;
}

InputConfig parseInput(JsonObjectReader &root, int version, QList<ConfigIssue> *issues)
{
    InputConfig input;
    const std::optional<QJsonObject> object = root.readObject("input"_L1);
    if (!object) {
        return input;
    }
    JsonObjectReader reader(*object, root.childPath("input"_L1), issues);
    input.tablet = reader.readBool("tablet"_L1).value_or(false);
    if (version >= HardwareFormat) {
        input.usbController = readEnum(reader, "usbController"_L1, UsbControllerNames).value_or(UsbController::Xhci);
    }
    if (version >= ComputerFormat) {
        input.usbPorts = readInt(reader, "usbPorts"_L1);
    }
    if (version >= QuickFormat) {
        input.keyboardLayout = reader.readString("keyboardLayout"_L1).value_or(QString());
    }
    reader.finish();
    return input;
}

UsbDeviceConfig parseUsbDevice(const QJsonObject &object, const QString &path, QList<ConfigIssue> *issues)
{
    JsonObjectReader reader(object, path, issues);
    UsbDeviceConfig device;
    device.id = reader.readString("id"_L1).value_or(QString());
    device.match = readEnum(reader, "match"_L1, UsbMatchNames).value_or(UsbMatch::Device);
    if (device.match == UsbMatch::Device) {
        device.vendorId = reader.readString("vendor"_L1).value_or(QString());
        device.productId = reader.readString("product"_L1).value_or(QString());
        device.serial = reader.readString("serial"_L1).value_or(QString());
    } else {
        device.port = reader.readString("port"_L1).value_or(QString());
    }
    device.name = reader.readString("name"_L1).value_or(QString());
    reader.finish();
    return device;
}

SharedFolderConfig parseSharedFolder(const QJsonObject &object, const QString &path, QList<ConfigIssue> *issues)
{
    JsonObjectReader reader(object, path, issues);
    SharedFolderConfig folder;
    folder.id = reader.readString("id"_L1).value_or(QString());
    folder.name = reader.readString("name"_L1).value_or(QString());
    folder.path = reader.readString("path"_L1).value_or(QString());
    folder.readOnly = reader.readBool("readOnly"_L1).value_or(false);
    folder.way = readEnum(reader, "way"_L1, ShareWayNames).value_or(ShareWay::Virtiofs);
    folder.pci = readPci(reader, "pci"_L1, issues).value_or(PciAddress{});
    reader.finish();
    return folder;
}

LifecycleConfig parseLifecycle(JsonObjectReader &root, int version, QList<ConfigIssue> *issues)
{
    LifecycleConfig lifecycle;
    const std::optional<QJsonObject> object = root.readObject("lifecycle"_L1);
    if (!object) {
        return lifecycle;
    }
    JsonObjectReader reader(*object, root.childPath("lifecycle"_L1), issues);
    lifecycle.autostart = reader.readBool("autostart"_L1).value_or(false);
    lifecycle.shutdownTimeoutSec = readInt(reader, "shutdownTimeoutSec"_L1);
    if (version >= OptionsFormat) {
        lifecycle.startOrder = readInt(reader, "startOrder"_L1);
        lifecycle.startDelaySec = readInt(reader, "startDelaySec"_L1);
        lifecycle.isProtected = reader.readBool("protected"_L1).value_or(false);
    }
    if (version >= SleepFormat) {
        lifecycle.pauseAtSleep = reader.readBool("pauseAtSleep"_L1).value_or(true);
        if (const std::optional<QJsonObject> snapshots = reader.readObject("autoSnapshots"_L1)) {
            JsonObjectReader item(*snapshots, reader.childPath("autoSnapshots"_L1), issues);
            lifecycle.autoSnapshots.schedule = readEnum(item, "schedule"_L1, SnapshotScheduleNames).value_or(SnapshotSchedule::Off);
            lifecycle.autoSnapshots.keep = readInt(item, "keep"_L1);
            item.finish();
        }
    }
    reader.finish();
    return lifecycle;
}

// ---------------------------------------------------------------------------------------
// Serialisation
// ---------------------------------------------------------------------------------------

void qualityToJson(const LinkQuality &quality, const QString &key, QJsonObject *backend)
{
    QJsonObject object;
    for (const auto &[name, number] : {std::pair(u"delayMs"_s, quality.delayMs),
                                       std::pair(u"jitterMs"_s, quality.jitterMs),
                                       std::pair(u"lossPerMille"_s, quality.lossPerMille),
                                       std::pair(u"rateKbit"_s, quality.rateKbit)}) {
        if (number != 0) {
            object.insert(name, static_cast<qint64>(number));
        }
    }
    if (!object.isEmpty()) {
        backend->insert(key, object);
    }
}

/// Only what is not the default.
void portToJson(const NetworkPort &port, QJsonObject *backend)
{
    switch (port.use) {
    case PortUse::All:
        break;
    case PortUse::Vlan:
        backend->insert(u"vlan"_s, port.vlan);
        break;
    case PortUse::Trunk: {
        QJsonObject trunk{{u"vlans"_s, port.trunk}};
        if (port.vlan != 0) {
            trunk.insert(u"untagged"_s, port.vlan);
        }
        backend->insert(u"trunk"_s, trunk);
        break;
    }
    case PortUse::Mirror:
        backend->insert(u"mirror"_s,
                        port.mirror.vlan != 0 ? QJsonObject{{u"vlan"_s, port.mirror.vlan}}
                                              : QJsonObject{{u"vm"_s, port.mirror.vm.toString(QUuid::WithoutBraces)}, {u"nic"_s, port.mirror.nic}});
        break;
    }
    qualityToJson(port.toGuest, u"toGuest"_s, backend);
    qualityToJson(port.fromGuest, u"fromGuest"_s, backend);
}

QJsonObject pciToJson(const PciAddress &address)
{
    return QJsonObject{{u"bus"_s, address.bus}, {u"slot"_s, address.slot}, {u"function"_s, address.function}};
}

// ---------------------------------------------------------------------------------------
// Validation helpers
// ---------------------------------------------------------------------------------------

bool matches(const QRegularExpression &expression, const QString &text)
{
    return expression.match(text).hasMatch();
}

/// Control characters other than newline and tab.
bool containsDisallowedControl(const QString &text)
{
    if (!text.isValidUtf16()) {
        return true;
    }
    for (const QChar c : text) {
        const char16_t code = c.unicode();
        if ((code < 0x20 && code != u'\n' && code != u'\t') || code == 0x7f) {
            return true;
        }
    }
    return false;
}

class Validator
{
public:
    explicit Validator(const VmConfig &config)
        : m_config(config)
    {
    }

    QList<ConfigIssue> run()
    {
        checkIdentity();
        checkMachine();
        checkFirmware();
        checkCpuAndMemory();
        checkScsiCards();
        checkDisks();
        checkCdroms();
        checkFloppies();
        checkNics();
        checkSerials();
        checkRng();
        checkAgents();
        checkVideo();
        checkSound();
        checkUsb();
        checkSharedFolders();
        checkAddresses();
        checkSpecialist();
        checkLinks();
        checkLifecycle();
        checkExtraArgs();
        return m_issues;
    }

private:
    void issue(const QString &path, const QString &message)
    {
        m_issues.append(ConfigIssue{path, message});
    }

    void checkIdentity()
    {
        if (m_config.formatVersion != CurrentFormatVersion) {
            issue(u"$.formatVersion"_s, i18n("must be %1", CurrentFormatVersion));
        }
        if (m_config.uuid.isNull()) {
            issue(u"$.uuid"_s, i18n("must be a UUID such as 6f1c2a0e-3b5d-4c8e-9a41-2d7e5b90c113"));
        }
        if (!isValidVmName(m_config.name)) {
            issue(u"$.name"_s, i18n("must be 1 to 64 characters from A-Z, a-z, 0-9, dot, underscore and hyphen, starting with a letter or digit"));
        }
        if (m_config.description.size() > Limits::MaxDescription || containsDisallowedControl(m_config.description)) {
            issue(u"$.description"_s, i18n("must be at most %1 characters without control characters", Limits::MaxDescription));
        }
        static const QRegularExpression osExpression(u"^[a-z0-9][a-z0-9._-]{0,63}\\z"_s);
        if (!m_config.os.isEmpty() && !matches(osExpression, m_config.os)) {
            issue(u"$.os"_s, i18n("must be empty or a short lower-case identifier such as debian13"));
        }
        if (!m_config.created.isValid()) {
            issue(u"$.created"_s, i18n("must be a date and time such as 2026-01-31T12:00:00Z"));
        }
        if (m_config.revision < 0) {
            issue(u"$.revision"_s, i18n("must not be negative"));
        }
    }

    void checkMachine()
    {
        static const QRegularExpression q35Expression(u"^pc-q35-[0-9]{1,3}\\.[0-9]{1,3}\\z"_s);
        static const QRegularExpression i440fxExpression(u"^pc-i440fx-[0-9]{1,3}\\.[0-9]{1,3}\\z"_s);
        if (isQ35() && !matches(q35Expression, m_config.machine.version)) {
            issue(u"$.machine.version"_s, i18n("must be a versioned q35 machine type such as pc-q35-10.2"));
        }
        if (!isQ35() && !matches(i440fxExpression, m_config.machine.version)) {
            issue(u"$.machine.version"_s, i18n("must be a versioned i440fx machine type such as pc-i440fx-10.2"));
        }
        if (!isQ35() && (!m_config.machine.pciPorts.isEmpty() || m_config.machine.pciBridge)) {
            issue(u"$.machine.pciPorts"_s, i18n("the i440fx chipset has no PCI Express ports and needs no PCI bridge"));
        }

        static const QRegularExpression portExpression(u"^rp[0-9]{1,3}\\z"_s);
        const QList<PciPort> &ports = m_config.machine.pciPorts;
        if (ports.size() > Limits::MaxPciPorts) {
            issue(u"$.machine.pciPorts"_s, i18n("has more than %1 entries", Limits::MaxPciPorts));
        }
        QSet<int> chassisNumbers;
        QSet<int> positions;
        QSet<int> slotsWithFunctionZero;
        QSet<int> usedSlots;
        for (qsizetype i = 0; i < ports.size(); ++i) {
            const PciPort &port = ports.at(i);
            const QString path = indexedPath(u"$.machine.pciPorts"_s, i);
            if (!matches(portExpression, port.id)) {
                issue(path + u".id"_s, i18n("must look like rp0, rp1, ..."));
            } else if (m_portIds.contains(port.id)) {
                issue(path + u".id"_s, i18n("is used more than once"));
            }
            m_portIds.insert(port.id);
            const bool slotValid = port.slot >= Limits::FirstPortSlot && port.slot <= Limits::LastPortSlot;
            const bool functionValid = port.function >= 0 && port.function <= 7;
            if (!slotValid) {
                issue(path + u".slot"_s, i18n("must be between %1 and %2", Limits::FirstPortSlot, Limits::LastPortSlot));
            }
            if (!functionValid) {
                issue(path + u".function"_s, i18n("must be between 0 and 7"));
            }
            if (port.chassis < 1 || port.chassis > 255) {
                issue(path + u".chassis"_s, i18n("must be between 1 and 255"));
            } else if (chassisNumbers.contains(port.chassis)) {
                issue(path + u".chassis"_s, i18n("is used more than once"));
            }
            chassisNumbers.insert(port.chassis);
            if (slotValid && functionValid) {
                const int position = port.slot * 8 + port.function;
                if (positions.contains(position)) {
                    issue(path, i18n("shares its slot and function with another port"));
                }
                positions.insert(position);
                usedSlots.insert(port.slot);
                if (port.function == 0) {
                    slotsWithFunctionZero.insert(port.slot);
                }
            }
        }
        for (const int slot : std::as_const(usedSlots)) {
            if (!slotsWithFunctionZero.contains(slot)) {
                issue(u"$.machine.pciPorts"_s, i18n("slot %1 has ports but none at function 0, so the guest would not see them", slot));
            }
        }
    }

    void checkCpuAndMemory()
    {
        const CpuConfig &cpu = m_config.cpu;
        const bool socketsValid = cpu.sockets >= 1 && cpu.sockets <= Limits::MaxSockets;
        const bool coresValid = cpu.cores >= 1 && cpu.cores <= Limits::MaxCpus;
        const bool threadsValid = cpu.threads >= 1 && cpu.threads <= Limits::MaxThreads;
        if (!socketsValid) {
            issue(u"$.cpu.sockets"_s, i18n("must be between 1 and %1", Limits::MaxSockets));
        }
        if (!coresValid) {
            issue(u"$.cpu.cores"_s, i18n("must be between 1 and %1", Limits::MaxCpus));
        }
        if (!threadsValid) {
            issue(u"$.cpu.threads"_s, i18n("must be 1 or 2"));
        }
        if (socketsValid && coresValid && threadsValid && cpu.total() > Limits::MaxCpus) {
            issue(u"$.cpu"_s, i18n("has more than %1 virtual CPUs in total", Limits::MaxCpus));
        }
        if (cpu.inUse < 0 || (socketsValid && coresValid && threadsValid && cpu.inUse > cpu.total())) {
            issue(u"$.cpu.inUse"_s, i18n("must be between 0 and the number of processors"));
        } else if (threadsValid && cpu.inUse % cpu.threads != 0) {
            issue(u"$.cpu.inUse"_s, i18n("must hold whole cores, with all their threads"));
        }
        if (cpu.numa && socketsValid && m_config.memory.sizeMiB < cpu.sockets) {
            issue(u"$.cpu.numa"_s, i18n("needs memory for each socket"));
        }
        if (cpu.model == CpuModel::Host && m_config.machine.accel != Accel::Kvm) {
            issue(u"$.cpu.model"_s, i18n("\"host\" needs KVM; use \"max\" with full emulation"));
        }
        if (cpu.hyperv && m_config.machine.accel != Accel::Kvm) {
            issue(u"$.cpu.hyperv"_s, i18n("the Hyper-V functions need KVM (machine.accel)"));
        }
        checkHypervFunctions();
        if (m_config.memory.sizeMiB < Limits::MinMemoryMiB || m_config.memory.sizeMiB > Limits::MaxMemoryMiB) {
            issue(u"$.memory.sizeMiB"_s, i18n("must be between %1 and %2", Limits::MinMemoryMiB, Limits::MaxMemoryMiB));
        }
        if (m_config.memory.maximumMiB != 0 && (m_config.memory.maximumMiB < m_config.memory.sizeMiB || m_config.memory.maximumMiB > Limits::MaxMemoryMiB)) {
            issue(u"$.memory.maximumMiB"_s, i18n("must be 0, or between the memory of the VM and %1", Limits::MaxMemoryMiB));
        }
    }

    /// ADV-13. In the order of the list, so that the same choice is always the same text.
    void checkHypervFunctions()
    {
        const QStringList &chosen = m_config.cpu.hypervFunctions;
        if (!chosen.isEmpty() && !m_config.cpu.hyperv) {
            issue(u"$.cpu.hypervFunctions"_s, i18n("need the usual Hyper-V functions (cpu.hyperv)"));
        }
        QStringList known;
        const auto allFunctions = Hardware::hypervFunctions();
        for (const Hardware::HypervFunction &function : allFunctions) {
            known.append(function.name);
        }
        qsizetype last = -1;
        for (const QString &name : chosen) {
            const qsizetype place = known.indexOf(name);
            if (place <= last) {
                issue(u"$.cpu.hypervFunctions"_s, i18n("must be some of these, each once and in this order: %1", known.join(u", "_s)));
                return;
            }
            last = place;
        }
    }

    [[nodiscard]] bool isQ35() const
    {
        return m_config.machine.chipset == Chipset::Q35;
    }

    /// CFG-26, FW-1, TPM-1.
    void checkFirmware()
    {
        if ((m_config.machine.firmware == Firmware::Uefi) != m_config.uefi.has_value()) {
            issue(u"$.uefi"_s, i18n("must be present exactly when machine.firmware is \"uefi\""));
        }
        if (m_config.uefi) {
            checkFile(m_config.uefi->variables, u"$.uefi.variables"_s);
            if (m_config.uefi->sizeBytes < Limits::MinVariablesBytes || m_config.uefi->sizeBytes > Limits::MaxVariablesBytes) {
                issue(u"$.uefi.sizeBytes"_s, i18n("must be between %1 and %2", Limits::MinVariablesBytes, Limits::MaxVariablesBytes));
            }
            if (m_config.uefi->secureBoot && !isQ35()) {
                issue(u"$.uefi.secureBoot"_s, i18n("Secure Boot needs the q35 chipset (machine.chipset)"));
            }
        }
        if (m_config.tpm.enabled && !isQ35()) {
            issue(u"$.tpm.enabled"_s, i18n("a TPM needs the q35 chipset (machine.chipset)"));
        }
    }

    /// Checks the PCI address of every device at once: the right kind of place, that exists,
    /// for one device only (CFG-13, CFG-27).
    void checkAddresses()
    {
        QSet<QString> occupied;
        const QList<Hardware::UsedAddress> used = Hardware::usedAddresses(m_config);
        for (const Hardware::UsedAddress &device : used) {
            const PciAddress &address = device.address;
            if (!checkPlace(device)) {
                continue;
            }
            const QString key = address.bus + u':' + QString::number(address.slot);
            if (occupied.contains(key)) {
                issue(device.path + u".bus"_s, i18n("this place already holds another device"));
            }
            occupied.insert(key);
        }
    }

    bool checkPlace(const Hardware::UsedAddress &device)
    {
        const PciAddress &address = device.address;
        const auto checkSlot = [&](int first, int last) {
            if (address.slot < first || address.slot > last || address.function != 0) {
                issue(device.path, i18n("must be at slot %1 to %2 and function 0", first, last));
                return false;
            }
            return true;
        };
        if (!isQ35()) {
            if (address.bus != I440fxBus) {
                issue(device.path + u".bus"_s, i18n("must be %1 with the i440fx chipset", QString(I440fxBus)));
                return false;
            }
            return checkSlot(Limits::FirstI440fxSlot, Limits::LastI440fxSlot);
        }
        if (address.bus == Q35RootBus && m_config.sound.model == SoundModel::Hda && m_config.sound.pci == address) {
            return checkSlot(Limits::Q35HdaSlot, Limits::Q35HdaSlot);
        }
        if (device.place == Hardware::Place::Conventional) {
            if (address.bus != PciBridgeId || !m_config.machine.pciBridge) {
                issue(device.path + u".bus"_s, i18n("must be the PCI bridge (%1), which machine.pciBridge has to give a port", QString(PciBridgeId)));
                return false;
            }
            return checkSlot(1, 31);
        }
        if (!m_portIds.contains(address.bus)) {
            issue(device.path + u".bus"_s, i18n("names a port that does not exist in machine.pciPorts"));
            return false;
        }
        if (address.slot != 0 || address.function != 0) {
            issue(device.path, i18n("a root port holds exactly one device, at slot 0 and function 0"));
        }
        return true;
    }

    void checkFile(const QString &file, const QString &path)
    {
        if (file.isEmpty() || file.size() > 4096) {
            issue(path, i18n("must be a file path of at most 4096 characters"));
            return;
        }
        if (containsControlCharacters(file)) {
            issue(path, i18n("must not contain control characters"));
            return;
        }
        if (!isAbsolutePath(file)) {
            const QString cleaned = QDir::cleanPath(file);
            if (cleaned == u".."_s || cleaned.startsWith(u"../"_s)) {
                issue(path, i18n("a relative path must stay inside the VM folder"));
            }
        }
    }

    void checkDisks()
    {
        static const QRegularExpression idExpression(u"^disk[0-9]{1,3}\\z"_s);
        if (m_config.disks.size() > Limits::MaxDisks) {
            issue(u"$.disks"_s, i18n("has more than %1 entries", Limits::MaxDisks));
        }
        QSet<QString> ids;
        for (qsizetype i = 0; i < m_config.disks.size(); ++i) {
            const DiskConfig &disk = m_config.disks.at(i);
            const QString path = indexedPath(u"$.disks"_s, i);
            if (!matches(idExpression, disk.id)) {
                issue(path + u".id"_s, i18n("must look like disk0, disk1, ..."));
            } else if (ids.contains(disk.id)) {
                issue(path + u".id"_s, i18n("is used more than once"));
            }
            ids.insert(disk.id);
            checkFile(disk.file, path + u".file"_s);
            checkBootIndex(disk.bootIndex, path);
            checkDiskBus(disk, path);
            checkPhysicalDisk(disk, path);
            checkDiskLimits(disk.limits, path + u".limits"_s);
            if (disk.encrypted && (disk.physical || disk.format != DiskFormat::Qcow2)) {
                issue(path + u".encrypted"_s, i18n("only a qcow2 image can be encrypted"));
            }
            if (disk.readOnly && !Hardware::canBeReadOnly(disk.bus)) {
                issue(path + u".readOnly"_s, i18n("a disk on %1 (bus) cannot be read-only", toString(disk.bus)));
            }
            if (disk.ioThread && !Hardware::canHaveIoThread(disk.bus)) {
                issue(path + u".ioThread"_s, i18n("only a VirtIO disk can have a thread of its own"));
            }
        }
    }

    /// STO-10.
    void checkDiskLimits(const DiskLimits &limits, const QString &path)
    {
        for (const DiskLimitName &limit : DiskLimitNames) {
            const qint64 value = limits.*limit.value;
            const bool isSize = limit.name.endsWith("KiB"_L1);
            const qint64 least = isSize ? Limits::MinDiskKiB : Limits::MinDiskOperations;
            const qint64 most = isSize ? Limits::MaxDiskKiB : Limits::MaxDiskOperations;
            if (value != 0 && (value < least || value > most)) {
                issue(path + u'.' + limit.name, i18n("must be 0, or between %1 and %2", least, most));
            }
        }
        if (limits.totalKiB != 0 && (limits.readKiB != 0 || limits.writeKiB != 0)) {
            issue(path + u".totalKiB"_s, i18n("must be 0 when reading or writing has a limit of its own"));
        }
        if (limits.totalOperations != 0 && (limits.readOperations != 0 || limits.writeOperations != 0)) {
            issue(path + u".totalOperations"_s, i18n("must be 0 when reading or writing has a limit of its own"));
        }
    }

    /// PHY-1, PHY-2.
    void checkPhysicalDisk(const DiskConfig &disk, const QString &path)
    {
        if (!disk.physical) {
            return;
        }
        if (!isLastingDiskName(disk.file)) {
            issue(path + u".file"_s, i18n("must be a name in /dev/disk/by-id for a physical disk"));
        } else if (m_physicalDisks.contains(disk.file)) {
            issue(path + u".file"_s, i18n("is used more than once"));
        }
        m_physicalDisks.insert(disk.file);
        if (disk.format != DiskFormat::Raw) {
            issue(path + u".format"_s, i18n("must be raw for a physical disk"));
        }
        if (disk.physical->sizeBytes < 1) {
            issue(path + u".physical.sizeBytes"_s, i18n("must be the size of the disk"));
        }
        if (disk.physical->serial.size() > 255 || containsControlCharacters(disk.physical->serial)) {
            issue(path + u".physical.serial"_s, i18n("must be at most 255 characters without control characters"));
        }
    }

    /// USB-2, USB-9.
    void checkUsb()
    {
        const InputConfig &input = m_config.input;
        if (input.usbController == UsbController::Xhci ? (input.usbPorts < 4 || input.usbPorts > Limits::MaxUsbPorts) : input.usbPorts != 4) {
            issue(u"$.input.usbPorts"_s, i18n("must be between 4 and %1 with an xhci controller, and 4 with another one", Limits::MaxUsbPorts));
        }
        if (!input.keyboardLayout.isEmpty() && !KeyboardLayouts::isId(input.keyboardLayout)) {
            issue(u"$.input.keyboardLayout"_s, i18n("must be empty or a keyboard layout such as us, de or us(intl)"));
        }
        static const QRegularExpression idExpression(u"^usbdev[0-9]{1,3}\\z"_s);
        static const QRegularExpression numberExpression(u"^[0-9a-f]{4}\\z"_s);
        const int used = Hardware::usedUsbPorts(m_config);
        if (used > Hardware::usbPorts(m_config.input)) {
            issue(u"$.usbDevices"_s, i18n("the USB controller has %1 places, and the virtual machine needs %2", Hardware::usbPorts(m_config.input), used));
        }
        QSet<QString> ids;
        QSet<QString> choices;
        for (qsizetype i = 0; i < m_config.usbDevices.size(); ++i) {
            const UsbDeviceConfig &device = m_config.usbDevices.at(i);
            const QString path = indexedPath(u"$.usbDevices"_s, i);
            if (!matches(idExpression, device.id)) {
                issue(path + u".id"_s, i18n("must look like usbdev0, usbdev1, ..."));
            } else if (ids.contains(device.id)) {
                issue(path + u".id"_s, i18n("is used more than once"));
            }
            ids.insert(device.id);
            if (device.match == UsbMatch::Port) {
                if (!isUsbPort(device.port)) {
                    issue(path + u".port"_s, i18n("must be a USB port such as 1-4 or 1-4.2"));
                }
            } else if (!matches(numberExpression, device.vendorId) || !matches(numberExpression, device.productId)) {
                issue(path, i18n("\"vendor\" and \"product\" must be four hexadecimal digits in lower case"));
            }
            if (device.serial.size() > 255 || containsControlCharacters(device.serial)) {
                issue(path + u".serial"_s, i18n("must be at most 255 characters without control characters"));
            }
            if (device.name.size() > 255 || containsControlCharacters(device.name)) {
                issue(path + u".name"_s, i18n("must be at most 255 characters without control characters"));
            }
            const QString choice = QStringList{device.vendorId, device.productId, device.port, device.serial}.join(u'\n');
            if (choices.contains(choice)) {
                issue(path, i18n("is chosen more than once"));
            }
            choices.insert(choice);
        }
    }

    /// SHR-1.
    void checkSharedFolders()
    {
        static const QRegularExpression idExpression(u"^share[0-9]{1,3}\\z"_s);
        if (m_config.sharedFolders.size() > Limits::MaxSharedFolders) {
            issue(u"$.sharedFolders"_s, i18n("has more than %1 entries", Limits::MaxSharedFolders));
        }
        QSet<QString> ids;
        QSet<QString> names;
        for (qsizetype i = 0; i < m_config.sharedFolders.size(); ++i) {
            const SharedFolderConfig &folder = m_config.sharedFolders.at(i);
            const QString path = indexedPath(u"$.sharedFolders"_s, i);
            if (!matches(idExpression, folder.id)) {
                issue(path + u".id"_s, i18n("must look like share0, share1, ..."));
            } else if (ids.contains(folder.id)) {
                issue(path + u".id"_s, i18n("is used more than once"));
            }
            ids.insert(folder.id);
            if (!isShareName(folder.name)) {
                issue(path + u".name"_s, i18n("must have 1 to 31 letters, digits, dots, - or _, and start with a letter or digit"));
            } else if (names.contains(folder.name)) {
                issue(path + u".name"_s, i18n("is used more than once"));
            }
            names.insert(folder.name);
            checkFile(folder.path, path + u".path"_s);
            if (!isAbsolutePath(folder.path) || QDir::cleanPath(folder.path) != folder.path) {
                issue(path + u".path"_s, i18n("must be the full path of a folder"));
            }
        }
    }

    void checkScsiCards()
    {
        const QList<ScsiCard> &cards = m_config.scsiCards;
        for (qsizetype i = 0; i < cards.size(); ++i) {
            const QString path = indexedPath(u"$.scsiCards"_s, i) + u".model"_s;
            if (Hardware::scsiCardUnits(cards.at(i).model) == 0) {
                issue(path, i18n("must be one of: %1", u"lsi-sas, lsi53c895a, megasas, pvscsi"_s));
            }
            if (std::ranges::contains(cards.first(i), cards.at(i).model, &ScsiCard::model)) {
                issue(path, i18n("is used more than once"));
            }
        }
    }

    void checkDiskBus(const DiskConfig &disk, const QString &path)
    {
        const QList<DiskBus> possible = Hardware::diskBuses(m_config.machine.chipset);
        if (!possible.contains(disk.bus)) {
            QStringList names;
            for (const DiskBus bus : possible) {
                names.append(toString(bus));
            }
            issue(path + u".bus"_s, i18n("the %1 chipset (machine.chipset) only has: %2", toString(m_config.machine.chipset), names.join(u", "_s)));
            return;
        }
        if (disk.bus == DiskBus::VirtioScsi) {
            if (!m_config.scsiController) {
                issue(path + u".bus"_s, i18n("needs the controller described by \"scsi\""));
            }
            checkUnit(disk.unit, Limits::MaxScsiDisks, &m_scsiUnits, path);
        } else if (const int units = Hardware::scsiCardUnits(disk.bus); units > 0) {
            if (!std::ranges::contains(m_config.scsiCards, disk.bus, &ScsiCard::model)) {
                issue(path + u".bus"_s, i18n("needs its card in \"scsiCards\""));
            }
            checkUnit(disk.unit, units, &m_cardUnits[disk.bus], path);
        } else if (disk.bus == DiskBus::Sata || disk.bus == DiskBus::Ide) {
            checkUnit(disk.unit, Hardware::controllerPorts(m_config.machine.chipset), &m_controllerUnits, path);
        } else if (disk.bus == DiskBus::Usb) {
            // Port 1 is that of the tablet.
            const int last = Hardware::usbPorts(m_config.input);
            if (disk.unit < Hardware::FirstUsbDiskPort || disk.unit > last) {
                issue(path + u".unit"_s, i18n("must be between %1 and %2", Hardware::FirstUsbDiskPort, last));
            } else if (m_usbUnits.contains(disk.unit)) {
                issue(path + u".unit"_s, i18n("is used more than once"));
            }
            m_usbUnits.insert(disk.unit);
        }
    }

    void checkUnit(int unit, int count, QSet<int> *taken, const QString &path)
    {
        if (unit < 0 || unit >= count) {
            issue(path + u".unit"_s, i18n("must be between 0 and %1", count - 1));
        } else if (taken->contains(unit)) {
            issue(path + u".unit"_s, i18n("is used more than once"));
        }
        taken->insert(unit);
    }

    /// Disks, CD drives and floppy drives share one boot order (CFG-23).
    void checkBootIndex(const std::optional<int> &bootIndex, const QString &path)
    {
        if (!bootIndex) {
            return;
        }
        if (*bootIndex < 1 || *bootIndex > 255) {
            issue(path + u".bootIndex"_s, i18n("must be between 1 and 255"));
        } else if (m_bootIndexes.contains(*bootIndex)) {
            issue(path + u".bootIndex"_s, i18n("is used more than once"));
        }
        m_bootIndexes.insert(*bootIndex);
    }

    void checkCdroms()
    {
        static const QRegularExpression idExpression(u"^cd[0-3]\\z"_s);
        if (m_config.cdroms.size() > Limits::MaxCdroms) {
            issue(u"$.cdroms"_s, i18n("has more than %1 entries", Limits::MaxCdroms));
        }
        QSet<QString> ids;
        for (qsizetype i = 0; i < m_config.cdroms.size(); ++i) {
            const CdromConfig &cdrom = m_config.cdroms.at(i);
            const QString path = indexedPath(u"$.cdroms"_s, i);
            if (!matches(idExpression, cdrom.id)) {
                issue(path + u".id"_s, i18n("must be cd0, cd1, cd2 or cd3"));
            } else if (ids.contains(cdrom.id)) {
                issue(path + u".id"_s, i18n("is used more than once"));
            }
            ids.insert(cdrom.id);
            // Disks on the same controller were checked before.
            checkUnit(cdrom.unit, Hardware::controllerPorts(m_config.machine.chipset), &m_controllerUnits, path);
            if (!cdrom.file.isEmpty()) {
                checkFile(cdrom.file, path + u".file"_s);
            }
            checkBootIndex(cdrom.bootIndex, path);
        }
    }

    void checkFloppies()
    {
        static const QRegularExpression idExpression(u"^fd[01]\\z"_s);
        if (m_config.floppies.size() > Limits::MaxFloppies) {
            issue(u"$.floppies"_s, i18n("has more than %1 entries", Limits::MaxFloppies));
        }
        if (!m_config.floppies.isEmpty() && isQ35()) {
            issue(u"$.floppies"_s, i18n("floppy drives need the i440fx chipset (machine.chipset)"));
        }
        QSet<QString> ids;
        QSet<int> units;
        for (qsizetype i = 0; i < m_config.floppies.size(); ++i) {
            const FloppyConfig &floppy = m_config.floppies.at(i);
            const QString path = indexedPath(u"$.floppies"_s, i);
            if (!matches(idExpression, floppy.id)) {
                issue(path + u".id"_s, i18n("must be fd0 or fd1"));
            } else if (ids.contains(floppy.id)) {
                issue(path + u".id"_s, i18n("is used more than once"));
            }
            ids.insert(floppy.id);
            checkUnit(floppy.unit, Limits::MaxFloppies, &units, path);
            if (!floppy.file.isEmpty()) {
                checkFile(floppy.file, path + u".file"_s);
            }
            checkBootIndex(floppy.bootIndex, path);
        }
    }

    void checkForward(const PortForward &forward, const QString &path, QSet<QString> *seen)
    {
        const QHostAddress address(forward.hostAddress);
        // The canonical spelling only: Qt also reads "1" or "127.1" as addresses.
        if (address.isNull() || address.toString() != forward.hostAddress || forward.hostAddress.contains(u'%')) {
            issue(path + u".hostAddress"_s, i18n("must be an IPv4 or IPv6 address such as 127.0.0.1 or ::1"));
        }
        if (forward.hostPort < 1 || forward.hostPort > 65535) {
            issue(path + u".hostPort"_s, i18n("must be between 1 and 65535"));
        }
        if (forward.guestPort < 1 || forward.guestPort > 65535) {
            issue(path + u".guestPort"_s, i18n("must be between 1 and 65535"));
        }
        const QString key = toString(forward.protocol) + u'|' + address.toString() + u'|' + QString::number(forward.hostPort);
        if (seen->contains(key)) {
            issue(path, i18n("the same host address and port is forwarded more than once"));
        }
        seen->insert(key);
    }

    void checkNics()
    {
        static const QRegularExpression idExpression(u"^net[0-9]{1,3}\\z"_s);
        static const QRegularExpression macExpression(u"^[0-9a-f]{2}(:[0-9a-f]{2}){5}\\z"_s);
        if (m_config.nics.size() > Limits::MaxNics) {
            issue(u"$.nics"_s, i18n("has more than %1 entries", Limits::MaxNics));
        }
        QSet<QString> ids;
        QSet<QString> macs;
        // Host ports are a host-wide resource, so forwards must be unique across all cards.
        QSet<QString> forwards;
        // The interface of this computer in each internal network.
        QHash<QString, QString> hostInterfaces;
        int isaCards = 0;
        for (qsizetype i = 0; i < m_config.nics.size(); ++i) {
            const NicConfig &nic = m_config.nics.at(i);
            const QString path = indexedPath(u"$.nics"_s, i);
            if (!matches(idExpression, nic.id)) {
                issue(path + u".id"_s, i18n("must look like net0, net1, ..."));
            } else if (ids.contains(nic.id)) {
                issue(path + u".id"_s, i18n("is used more than once"));
            }
            ids.insert(nic.id);
            if (!matches(macExpression, nic.mac)) {
                issue(path + u".mac"_s, i18n("must be a lower-case MAC address such as 52:54:00:12:34:56"));
            } else {
                bool ok = false;
                const uint firstOctet = nic.mac.left(2).toUInt(&ok, 16);
                if (!ok || (firstOctet & 1U) != 0 || nic.mac == u"00:00:00:00:00:00"_s) {
                    issue(path + u".mac"_s, i18n("must be a unicast address (the first byte must be even)"));
                } else if (macs.contains(nic.mac)) {
                    issue(path + u".mac"_s, i18n("is used more than once"));
                }
                macs.insert(nic.mac);
            }
            if (nic.backend != NicBackend::Passt && !nic.forwards.isEmpty()) {
                issue(path + u".backend"_s, i18n("port forwards need the passt backend"));
            }
            checkNicNetwork(nic, path, &hostInterfaces);
            if (nic.forwards.size() > Limits::MaxForwards) {
                issue(path + u".backend.forwards"_s, i18n("has more than %1 entries", Limits::MaxForwards));
            }
            for (qsizetype f = 0; f < nic.forwards.size(); ++f) {
                checkForward(nic.forwards.at(f), indexedPath(path + u".backend.forwards"_s, f), &forwards);
            }
            if (!Hardware::nicModels(m_config.machine.chipset).contains(nic.model)) {
                issue(path + u".model"_s, i18n("%1 does not fit the %2 chipset (machine.chipset)", toString(nic.model), toString(m_config.machine.chipset)));
            }
            if (nic.mtu != 0 && (nic.mtu < Limits::MinMtu || nic.mtu > Limits::MaxMtu)) {
                issue(path + u".mtu"_s, i18n("must be 0, or between %1 and %2", Limits::MinMtu, Limits::MaxMtu));
            } else if (nic.mtu != 0 && !Hardware::canHaveMtu(nic)) {
                issue(path + u".mtu"_s, i18n("needs a virtio card or the passt backend, which tell the guest"));
            }
            isaCards += nic.model == NicModel::Ne2000 ? 1 : 0;
        }
        if (isaCards > 1) {
            issue(u"$.nics"_s, i18n("only one card can be an ne2000, because its address is fixed"));
        }
        if (isaCards > 0 && m_config.sound.model == SoundModel::Gus) {
            issue(u"$.nics"_s, i18n("an ne2000 and a Gravis Ultrasound use the same addresses; choose another network card, such as ne2000-pci"));
        }
    }

    void checkPort(const NicConfig &nic, const QString &path)
    {
        const NetworkPort &port = nic.port;
        const auto isVlan = [](int vlan) {
            return vlan >= 1 && vlan <= Limits::MaxVlan;
        };
        if (port.use == PortUse::Vlan && !isVlan(port.vlan)) {
            issue(path + u".vlan"_s, i18n("must be between 1 and %1", Limits::MaxVlan));
        } else if (port.use == PortUse::Trunk) {
            const auto vlans = parseVlans(port.trunk.toStdString());
            if (!vlans || normalizedVlans(port.trunk) != port.trunk) {
                issue(path + u".trunk.vlans"_s, i18n("must be a list of VLANs in order, such as 10,20-30"));
            } else if (port.vlan != 0 && (!isVlan(port.vlan) || vlans->test(static_cast<std::size_t>(port.vlan)))) {
                issue(path + u".trunk.untagged"_s, i18n("must be a VLAN from 1 to %1 that is not in the list", Limits::MaxVlan));
            }
        } else if (port.use == PortUse::Mirror) {
            const MirrorSource &source = port.mirror;
            const bool ofVlan = isVlan(source.vlan) && source.vm.isNull() && source.nic.isEmpty();
            static const QRegularExpression idExpression(u"^net[0-9]{1,3}\\z"_s);
            const bool ofCard = source.vlan == 0 && !source.vm.isNull() && matches(idExpression, source.nic);
            if (!ofVlan && !ofCard) {
                issue(path + u".mirror"_s, i18n("must name a VLAN, or a virtual machine and its network card"));
            } else if (source.vm == m_config.uuid && source.nic == nic.id) {
                issue(path + u".mirror"_s, i18n("must be another card than this one"));
            }
        }
        for (const auto &[key, quality] : {std::pair(u".toGuest"_s, port.toGuest), std::pair(u".fromGuest"_s, port.fromGuest)}) {
            if (!quality.isValid()) {
                issue(path + key,
                      i18n("must have a delay of at most %1 ms, a variation that is not larger than the delay, and a speed of 0 or %2 to %3 kbit/s",
                           LinkQuality::MaxDelayMs,
                           LinkQuality::MinRateKbit,
                           LinkQuality::MaxRateKbit));
            }
        }
    }

    void checkNicNetwork(const NicConfig &nic, const QString &path, QHash<QString, QString> *hostInterfaces)
    {
        if (nic.backend == NicBackend::Bridge && !isInterfaceName(nic.bridge)) {
            issue(path + u".backend.bridge"_s, i18n("must be the name of a network interface, with at most 15 characters"));
        }
        if (nic.backend != NicBackend::Internal) {
            return;
        }
        checkPort(nic, path + u".backend"_s);
        if (!isNetworkName(nic.network)) {
            issue(path + u".backend.network"_s, i18n("must have 1 to 32 letters, digits, - or _"));
        }
        if (!nic.hostInterface.isEmpty() && !isInterfaceName(nic.hostInterface)) {
            issue(path + u".backend.hostInterface"_s, i18n("must be the name of a network interface, with at most 15 characters"));
        }
        if (hostInterfaces->value(nic.network, nic.hostInterface) != nic.hostInterface) {
            issue(path + u".backend.hostInterface"_s, i18n("must be the same for all cards in the network %1", nic.network));
        }
        hostInterfaces->insert(nic.network, nic.hostInterface);
    }

    void checkSerials()
    {
        QSet<QString> devices;
        static const QRegularExpression idExpression(u"^serial[0-3]\\z"_s);
        if (m_config.serials.size() > Limits::MaxSerials) {
            issue(u"$.serials"_s, i18n("has more than %1 entries", Limits::MaxSerials));
        }
        QSet<QString> ids;
        for (qsizetype i = 0; i < m_config.serials.size(); ++i) {
            const SerialConfig &serial = m_config.serials.at(i);
            const QString path = indexedPath(u"$.serials"_s, i);
            if (!matches(idExpression, serial.id)) {
                issue(path + u".id"_s, i18n("must be serial0, serial1, serial2 or serial3"));
            } else if (ids.contains(serial.id)) {
                issue(path + u".id"_s, i18n("is used more than once"));
            }
            ids.insert(serial.id);
            if (serial.backend == SerialBackend::Host) {
                if (!serial.device.startsWith(u"/dev/"_s) || serial.device.size() > 255 || containsControlCharacters(serial.device)
                    || QDir::cleanPath(serial.device) != serial.device) {
                    issue(path + u".device"_s, i18n("must be a device such as /dev/ttyUSB0"));
                } else if (devices.contains(serial.device)) {
                    issue(path + u".device"_s, i18n("is used more than once"));
                }
                devices.insert(serial.device);
            }
        }
    }

    /// The options of the page Advanced (ADV-2 to ADV-10).
    void checkSpecialist()
    {
        QSet<QString> names;
        const QList<CpuFeature> &features = m_config.cpu.features;
        if (features.size() > Limits::MaxCpuFeatures) {
            issue(u"$.cpu.features"_s, i18n("has more than %1 entries", Limits::MaxCpuFeatures));
        }
        for (qsizetype i = 0; i < features.size(); ++i) {
            const QString path = indexedPath(u"$.cpu.features"_s, i) + u".name"_s;
            if (!isCpuFeatureName(features.at(i).name)) {
                issue(path, i18n("must be the name of a processor function, such as aes"));
            } else if (names.contains(features.at(i).name)) {
                issue(path, i18n("is used more than once"));
            }
            names.insert(features.at(i).name);
        }

        const HostShareConfig &share = m_config.hostShare;
        if (share.limitPercent != 0 && (share.limitPercent < Limits::MinLimitPercent || share.limitPercent > Limits::MaxCpus * 100)) {
            issue(u"$.hostShare.limitPercent"_s, i18n("must be 0, or between %1 and %2", Limits::MinLimitPercent, Limits::MaxCpus * 100));
        }
        // In order and each once, so that the same choice is always the same text.
        for (qsizetype i = 0; i < share.cpus.size(); ++i) {
            if (share.cpus.at(i) < 0 || share.cpus.at(i) >= Limits::MaxHostCpus || (i > 0 && share.cpus.at(i) <= share.cpus.at(i - 1))) {
                issue(indexedPath(u"$.hostShare.cpus"_s, i), i18n("must be a processor number that is higher than the one before"));
                break;
            }
        }

        if (m_config.machine.iommu != Iommu::None && !isQ35()) {
            issue(u"$.machine.iommu"_s, i18n("needs the q35 chipset (machine.chipset)"));
        }
        if (m_config.machine.generationId && m_config.machine.generationId->isNull()) {
            issue(u"$.machine.generationId"_s, i18n("must be a UUID"));
        }
        if ((m_config.watchdog.enabled && !isQ35()) != m_config.watchdog.pci.has_value()) {
            issue(u"$.watchdog"_s, i18n("\"pci\" must be present exactly when it is enabled with the i440fx chipset"));
        }

        checkSmbios();
    }

    /// VSK-1, SHM-1, CRD-1.
    void checkLinks()
    {
        const VsockConfig &vsock = m_config.vsock;
        if (vsock.number != 0 && (vsock.number < Limits::MinVsockNumber || vsock.number > Limits::MaxVsockNumber)) {
            issue(u"$.vsock.number"_s, i18n("must be 0, or between %1 and %2", Limits::MinVsockNumber, Limits::MaxVsockNumber));
        }
        if ((vsock.number != 0) != vsock.pci.has_value()) {
            issue(u"$.vsock"_s, i18n("\"pci\" must be present exactly when there is a number"));
        }
        const MemoryBlockConfig &block = m_config.memoryBlock;
        if (!block.name.isEmpty()) {
            if (!isMemoryBlockName(block.name)) {
                issue(u"$.memoryBlock.name"_s, i18n("must be at most 40 letters, digits, dots, underscores and hyphens, starting with a letter or digit"));
            }
            if (!isMemoryBlockSize(block.sizeMiB)) {
                issue(u"$.memoryBlock.sizeMiB"_s, i18n("must be 1, 2, 4 and so on up to %1", Limits::MaxMemoryBlockMiB));
            }
        } else if (block.sizeMiB != 0) {
            issue(u"$.memoryBlock.sizeMiB"_s, i18n("must be 0 without a name"));
        }
        if (block.name.isEmpty() == block.pci.has_value()) {
            issue(u"$.memoryBlock"_s, i18n("\"pci\" must be present exactly when there is a name"));
        }
        checkSmartcard();
        checkCards();
    }

    /// CARD-3, CARD-4, CARD-12.
    void checkCards()
    {
        static const QRegularExpression idExpression(u"^card[0-9]{1,3}\\z"_s);
        static const QRegularExpression numberExpression(u"^[0-9a-f]{4}\\z"_s);
        static const QRegularExpression macExpression(u"^[0-9a-f][02468ace](:[0-9a-f]{2}){5}\\z"_s);
        QSet<QString> ids;
        QSet<QString> places;
        for (qsizetype i = 0; i < m_config.cards.size(); ++i) {
            const CardConfig &card = m_config.cards.at(i);
            const QString path = indexedPath(u"$.cards"_s, i);
            if (!matches(idExpression, card.id)) {
                issue(path + u".id"_s, i18n("must look like card0, card1, ..."));
            } else if (ids.contains(card.id)) {
                issue(path + u".id"_s, i18n("is used more than once"));
            }
            ids.insert(card.id);
            if (!isCardAddress(card.address)) {
                issue(path + u".address"_s, i18n("must be the place of a card such as 0000:01:00.0"));
            }
            if (!card.part && places.contains(card.address)) {
                issue(path + u".address"_s, i18n("is used more than once"));
            }
            places.insert(card.address);
            if (!matches(numberExpression, card.vendorId) || !matches(numberExpression, card.productId)) {
                issue(path, i18n("\"vendor\" and \"product\" must be four hexadecimal digits in lower case"));
            }
            if (card.name.size() > 255 || containsControlCharacters(card.name)) {
                issue(path + u".name"_s, i18n("must be at most 255 characters without control characters"));
            }
            if (card.pci.function != 0) {
                issue(path + u".pci.function"_s, i18n("must be 0, because the functions of a card go together"));
            }
            if (card.part) {
                if (card.makeParts < 1 || card.makeParts > Limits::MaxCardParts) {
                    issue(path + u".makeParts"_s, i18n("must be between 1 and %1", Limits::MaxCardParts));
                }
                if (!card.mac.isEmpty() && !matches(macExpression, card.mac)) {
                    issue(path + u".mac"_s, i18n("must be a lower-case MAC address such as 52:54:00:12:34:56"));
                }
            } else {
                QList<int> sorted = card.functions;
                std::ranges::sort(sorted);
                if (sorted.isEmpty() || sorted.constFirst() != 0 || sorted.constLast() > 7 || std::ranges::adjacent_find(sorted) != sorted.end()) {
                    issue(path + u".functions"_s, i18n("must be different numbers from 0 to 7, with 0 among them"));
                }
            }
        }
    }

    void checkSmartcard()
    {
        const SmartcardConfig &card = m_config.smartcard;
        if ((card.source != CardSource::None) != card.pci.has_value()) {
            issue(u"$.smartcard"_s, i18n("\"pci\" must be present exactly when there is a reader"));
        }
        if (card.source != CardSource::Certificates) {
            if (!card.folder.isEmpty() || !card.certificates.isEmpty()) {
                issue(u"$.smartcard"_s, i18n("\"folder\" and \"certificates\" are only for a card with certificates"));
            }
            return;
        }
        if (!isAbsolutePath(card.folder)) {
            issue(u"$.smartcard.folder"_s, i18n("must be an absolute path"));
        }
        if (card.certificates.size() != Limits::CardCertificates || !std::ranges::all_of(card.certificates, isCertificateName)) {
            issue(u"$.smartcard.certificates"_s,
                  i18n("must have three names of at most %1 letters, digits, dots, underscores, hyphens and spaces", Limits::MaxCertificateName));
        }
    }

    /// ADV-9, ADV-12. The tables of the BIOS hold plain text.
    void checkSmbios()
    {
        const auto isPlain = [](const QString &text) {
            return std::ranges::all_of(text, [](QChar c) {
                return c.unicode() >= 0x20 && c.unicode() < 0x7f;
            });
        };
        SmbiosConfig smbios = m_config.smbios;
        const auto allFields = smbiosFields();
        for (const SmbiosField &field : allFields) {
            const QString &text = field.text(smbios);
            if (text.size() > Limits::MaxSmbiosText || !isPlain(text)) {
                const QString group = field.group.isEmpty() ? QString() : field.group + u'.';
                issue(u"$.smbios."_s + group + field.key, i18n("must be at most %1 characters without accents", Limits::MaxSmbiosText));
            }
        }
        static const QRegularExpression releaseExpression(u"^(25[0-5]|2[0-4][0-9]|1?[0-9]{1,2})\\.(25[0-5]|2[0-4][0-9]|1?[0-9]{1,2})\\z"_s);
        if (!smbios.firmware.release.isEmpty() && !matches(releaseExpression, smbios.firmware.release)) {
            issue(u"$.smbios.firmware.release"_s, i18n("must be two numbers up to 255, such as 4.2"));
        }
        if (smbios.texts.size() > Limits::MaxSmbiosTexts) {
            issue(u"$.smbios.texts"_s, i18n("has more than %1 entries", Limits::MaxSmbiosTexts));
        }
        for (qsizetype i = 0; i < smbios.texts.size(); ++i) {
            const QString &text = smbios.texts.at(i);
            if (text.isEmpty() || text.size() > Limits::MaxSmbiosOwnText || !isPlain(text)) {
                issue(indexedPath(u"$.smbios.texts"_s, i), i18n("must have 1 to %1 characters without accents", Limits::MaxSmbiosOwnText));
            }
        }
    }

    void checkRng()
    {
        if (m_config.rng.enabled != m_config.rng.pci.has_value()) {
            issue(u"$.rng"_s, i18n("\"pci\" must be present exactly when the device is enabled"));
        }
    }

    void checkAgents()
    {
        const GuestAgentConfig &agents = m_config.agents;
        if ((agents.spice || agents.qemu) != agents.pci.has_value()) {
            issue(u"$.guestAgents"_s, i18n("\"pci\" must be present exactly when one of the agents is switched on"));
        }
    }

    void checkVideo()
    {
        const VideoConfig &video = m_config.video;
        if (video.screens < 1 || video.screens > Limits::MaxScreens) {
            issue(u"$.video.screens"_s, i18n("must be between 1 and %1", Limits::MaxScreens));
        } else if (video.screens > 1 && video.model != VideoModel::Virtio) {
            issue(u"$.video.screens"_s, i18n("only the virtio display adapter (video.model) can have more than one screen"));
        }
        if (video.acceleration && video.model != VideoModel::Virtio) {
            issue(u"$.video.acceleration"_s, i18n("needs the virtio display adapter (video.model)"));
        }
        if (video.acceleration && m_config.spiceScreen) {
            // QEMU can only show a picture from the graphics card in one way at a time.
            issue(u"$.video.acceleration"_s, i18n("cannot be used together with a screen for other viewers (spiceScreen)"));
        }
        if (!video.renderCard.isEmpty() && !isCardAddress(video.renderCard)) {
            issue(u"$.video.renderCard"_s, i18n("must be the place of a card such as 0000:01:00.0"));
        }
        if (video.model == VideoModel::None && m_config.serials.isEmpty()) {
            issue(u"$.video.model"_s, i18n("without a display adapter the virtual machine needs a serial port"));
        }
    }

    void checkSound()
    {
        const SoundConfig &sound = m_config.sound;
        if (!Hardware::soundModels(m_config.machine.chipset).contains(sound.model)) {
            issue(u"$.sound.model"_s, i18n("%1 does not fit the %2 chipset (machine.chipset)", toString(sound.model), toString(m_config.machine.chipset)));
        }
        if ((Hardware::placeOf(sound.model) != Hardware::Place::None) != sound.pci.has_value()) {
            issue(u"$.sound"_s, i18n("\"pci\" must be present exactly for a sound card on the PCI bus"));
        }
        if (sound.microphone && (sound.model == SoundModel::None || sound.output != SoundOutput::PipeWire)) {
            issue(u"$.sound.microphone"_s, i18n("the microphone needs a sound card and the output pipewire"));
        }
    }

    void checkLifecycle()
    {
        const int timeout = m_config.lifecycle.shutdownTimeoutSec;
        if (timeout < 1 || timeout > Limits::MaxShutdownTimeoutSec) {
            issue(u"$.lifecycle.shutdownTimeoutSec"_s, i18n("must be between 1 and %1", Limits::MaxShutdownTimeoutSec));
        }
        if (m_config.lifecycle.startOrder < 0 || m_config.lifecycle.startOrder > Limits::MaxStartOrder) {
            issue(u"$.lifecycle.startOrder"_s, i18n("must be between 0 and %1", Limits::MaxStartOrder));
        }
        if (m_config.lifecycle.startDelaySec < 0 || m_config.lifecycle.startDelaySec > Limits::MaxStartDelaySec) {
            issue(u"$.lifecycle.startDelaySec"_s, i18n("must be between 0 and %1", Limits::MaxStartDelaySec));
        }
        if (const int keep = m_config.lifecycle.autoSnapshots.keep; keep < 1 || keep > Limits::MaxAutoSnapshots) {
            issue(u"$.lifecycle.autoSnapshots.keep"_s, i18n("must be between 1 and %1", Limits::MaxAutoSnapshots));
        }
    }

    void checkExtraArgs()
    {
        if (m_config.extraArgs.size() > Limits::MaxExtraArgs) {
            issue(u"$.extraArgs"_s, i18n("has more than %1 entries", Limits::MaxExtraArgs));
        }
        for (qsizetype i = 0; i < m_config.extraArgs.size(); ++i) {
            const QString &argument = m_config.extraArgs.at(i);
            if (argument.size() > 4096 || containsControlCharacters(argument)) {
                issue(indexedPath(u"$.extraArgs"_s, i), i18n("must be at most 4096 characters without control characters"));
            }
        }
    }

    const VmConfig &m_config;
    QList<ConfigIssue> m_issues;
    QSet<QString> m_portIds;
    QSet<int> m_controllerUnits;
    QSet<int> m_scsiUnits;
    QSet<int> m_usbUnits;
    QSet<QString> m_physicalDisks;
    QMap<DiskBus, QSet<int>> m_cardUnits;
    QSet<int> m_bootIndexes;
};

} // namespace

// ---------------------------------------------------------------------------------------
// Public interface
// ---------------------------------------------------------------------------------------

bool isValidVmName(const QString &name)
{
    static const QRegularExpression expression(u"^[A-Za-z0-9][A-Za-z0-9._-]{0,63}\\z"_s);
    return matches(expression, name);
}

QString toString(Chipset chipset)
{
    return enumName(chipset, ChipsetNames);
}

QString toString(Firmware firmware)
{
    return enumName(firmware, FirmwareNames);
}

QString toString(SnapshotSchedule schedule)
{
    return enumName(schedule, SnapshotScheduleNames);
}

QString toString(ClockBase clock)
{
    return enumName(clock, ClockBaseNames);
}

QString toString(DiskBus bus)
{
    return enumName(bus, DiskBusNames);
}

QString toString(NicModel model)
{
    return enumName(model, NicModelNames);
}

QString toString(SoundModel model)
{
    return enumName(model, SoundModelNames);
}

QString toString(SoundOutput output)
{
    return enumName(output, SoundOutputNames);
}

QString toString(UsbController controller)
{
    return enumName(controller, UsbControllerNames);
}

QString toString(UsbMatch match)
{
    return enumName(match, UsbMatchNames);
}

QString toString(ShareWay way)
{
    return enumName(way, ShareWayNames);
}

QString toString(Accel accel)
{
    return enumName(accel, AccelNames);
}

QString toString(CpuModel model)
{
    return enumName(model, CpuModelNames);
}

QString toString(Iommu iommu)
{
    return enumName(iommu, IommuNames);
}

QString toString(CardSource source)
{
    return enumName(source, CardSourceNames);
}

QString toString(WatchdogAction action)
{
    return enumName(action, WatchdogActionNames);
}

bool isCpuFeatureName(const QString &name)
{
    static const QRegularExpression expression(u"^[a-z0-9][a-z0-9._-]{0,47}\\z"_s);
    return expression.match(name).hasMatch();
}

QString toString(DiskFormat format)
{
    return enumName(format, DiskFormatNames);
}

bool isCardAddress(const QString &text)
{
    static const QRegularExpression expression(u"^[0-9a-f]{4}:[0-9a-f]{2}:[0-9a-f]{2}\\.[0-7]\\z"_s);
    return matches(expression, text);
}

bool isUsbPort(const QString &port)
{
    // The kernel allows five hubs between the computer and a device.
    static const QRegularExpression expression(u"^[1-9][0-9]{0,2}-[1-9][0-9]{0,2}(\\.[1-9][0-9]{0,2}){0,5}\\z"_s);
    return matches(expression, port);
}

bool isShareName(const QString &name)
{
    static const QRegularExpression expression(u"^[A-Za-z0-9][A-Za-z0-9._-]{0,30}\\z"_s);
    return matches(expression, name);
}

bool isMemoryBlockName(const QString &name)
{
    static const QRegularExpression expression(u"^[A-Za-z0-9][A-Za-z0-9._-]{0,39}\\z"_s);
    return matches(expression, name);
}

bool isMemoryBlockSize(qint64 sizeMiB)
{
    return sizeMiB > 0 && sizeMiB <= Limits::MaxMemoryBlockMiB && std::has_single_bit(static_cast<quint64>(sizeMiB));
}

bool isCertificateName(const QString &name)
{
    static const QRegularExpression expression(u"^[A-Za-z0-9][A-Za-z0-9 ._-]*\\z"_s);
    return name.size() <= Limits::MaxCertificateName && matches(expression, name);
}

bool isLastingDiskName(const QString &file)
{
    static const QString folder = u"/dev/disk/by-id/"_s;
    const QString name = file.mid(folder.size());
    return file.startsWith(folder) && !name.isEmpty() && name.size() <= 255 && !name.contains(u'/') && name != u"."_s && name != u".."_s;
}

bool isInterfaceName(const QString &name)
{
    // The kernel refuses "/", ":" and white space. Other than ASCII is possible but not seen.
    static const QRegularExpression expression(u"^[!-~]{1,15}\\z"_s);
    return expression.match(name).hasMatch() && !name.contains(u'/') && !name.contains(u':') && name != u"."_s && name != u".."_s;
}

QString normalizedVlans(const QString &text)
{
    const auto vlans = parseVlans(text.toStdString());
    return vlans ? QString::fromStdString(vlansText(*vlans)) : QString();
}

bool isNetworkName(const QString &name)
{
    static const QRegularExpression expression(u"^[A-Za-z0-9_-]{1,32}\\z"_s);
    return expression.match(name).hasMatch();
}

QString toString(SerialBackend backend)
{
    return enumName(backend, SerialBackendNames);
}

QString toString(NicBackend backend)
{
    return enumName(backend, NicBackendNames);
}

QString toString(DiskCache cache)
{
    return enumName(cache, DiskCacheNames);
}

QString toString(VideoModel model)
{
    return enumName(model, VideoModelNames);
}

QString toString(ForwardProtocol protocol)
{
    return enumName(protocol, ForwardProtocolNames);
}

Result<int> VmConfig::storedFormatVersion(const QByteArray &data)
{
    const QJsonDocument document = QJsonDocument::fromJson(data);
    QList<ConfigIssue> issues;
    JsonObjectReader root(document.object(), u"$"_s, &issues);
    const std::optional<qint64> version = root.readInteger("formatVersion"_L1, 1, IntMax);
    if (!version) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration is not valid."), issueTexts(issues));
    }
    return static_cast<int>(*version);
}

Result<VmConfig> VmConfig::fromJson(const QByteArray &data)
{
    if (data.size() > MaxConfigBytes) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration is larger than the allowed %1 bytes.", MaxConfigBytes));
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration is not valid JSON: %1 (at byte %2).", parseError.errorString(), parseError.offset));
    }
    if (!document.isObject()) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration must be a JSON object."));
    }

    QList<ConfigIssue> issues;
    JsonObjectReader root(document.object(), u"$"_s, &issues);

    // The format version decides whether the rest can be interpreted at all.
    const std::optional<qint64> formatVersion = root.readInteger("formatVersion"_L1, 1, IntMax);
    if (!formatVersion) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration is not valid."), issueTexts(issues));
    }
    if (*formatVersion > CurrentFormatVersion) {
        return fail(ErrorCode::ConfigTooNew,
                    i18n("This configuration uses format version %1. This version of the application reads up to version %2; a newer version is needed.",
                         *formatVersion,
                         CurrentFormatVersion));
    }

    VmConfig config;

    if (const std::optional<QString> text = root.readString("uuid"_L1)) {
        const QUuid uuid = QUuid::fromString(*text);
        // Only the canonical lower-case form is accepted, so one VM has one spelling.
        if (!uuid.isNull() && uuid.toString(QUuid::WithoutBraces) == *text) {
            config.uuid = uuid;
        }
    }
    config.name = root.readString("name"_L1).value_or(QString());
    config.description = root.readString("description"_L1).value_or(QString());
    config.os = root.readString("os"_L1).value_or(QString());
    if (const std::optional<QString> text = root.readString("created"_L1)) {
        const QDateTime created = QDateTime::fromString(*text, Qt::ISODate);
        // Exactly the form toJson() writes: UTC, whole seconds.
        if (created.isValid() && created.toUTC().toString(Qt::ISODate) == *text) {
            config.created = created;
        }
    }
    config.revision = root.readInteger("revision"_L1, -Int64Exact, Int64Exact).value_or(0);
    const int version = static_cast<int>(*formatVersion);
    config.machine = parseMachine(root, version, &issues);
    config.cpu = parseCpu(root, version, &issues);
    config.memory = parseMemory(root, version, &issues);
    config.disks = readObjectList<DiskConfig>(root, "disks"_L1, Limits::MaxDisks, &issues, [&issues, version](const QJsonObject &item, const QString &path) {
        return parseDisk(item, path, version, &issues);
    });
    // Version 1 had no CD drives, a plain VGA adapter and no tablet, which is what the
    // defaults describe. Its documents do not have these keys (CFG-21).
    if (version >= 2) {
        config.cdroms = readObjectList<CdromConfig>(root, "cdroms"_L1, Limits::MaxCdroms, &issues, [&issues](const QJsonObject &item, const QString &path) {
            return parseCdrom(item, path, &issues);
        });
        config.video = parseVideo(root, version, &issues);
        config.input = parseInput(root, version, &issues);
    }
    // Likewise, everything version 3 added has a default that describes what there was (CFG-25).
    if (version >= HardwareFormat) {
        config.uefi = parseUefi(root, &issues);
        config.tpm = parseTpm(root, &issues);
        config.sound = parseSound(root, version, &issues);
        config.floppies =
            readObjectList<FloppyConfig>(root, "floppies"_L1, Limits::MaxFloppies, &issues, [&issues](const QJsonObject &item, const QString &path) {
                return parseFloppy(item, path, &issues);
            });
        if (const std::optional<QJsonObject> object = root.readObject("scsi"_L1, false)) {
            JsonObjectReader reader(*object, root.childPath("scsi"_L1), &issues);
            config.scsiController = readPci(reader, "pci"_L1, &issues);
            reader.finish();
        }
        config.scsiCards = readObjectList<ScsiCard>(
            root,
            "scsiCards"_L1,
            Limits::MaxScsiCards,
            &issues,
            [&issues](const QJsonObject &item, const QString &path) {
                return parseScsiCard(item, path, &issues);
            },
            false);
    }
    config.nics = readObjectList<NicConfig>(root, "nics"_L1, Limits::MaxNics, &issues, [&issues, version](const QJsonObject &item, const QString &path) {
        return parseNic(item, path, version, &issues);
    });
    config.serials =
        readObjectList<SerialConfig>(root, "serials"_L1, Limits::MaxSerials, &issues, [&issues, version](const QJsonObject &item, const QString &path) {
            return parseSerial(item, path, version, &issues);
        });
    config.rng = parseRng(root, &issues);
    if (version >= AgentsFormat) {
        config.agents = parseAgents(root, &issues);
    }
    if (version >= ComputerFormat) {
        config.usbDevices =
            readObjectList<UsbDeviceConfig>(root, "usbDevices"_L1, Limits::MaxUsbPorts, &issues, [&issues](const QJsonObject &item, const QString &path) {
                return parseUsbDevice(item, path, &issues);
            });
        config.sharedFolders = readObjectList<SharedFolderConfig>(root,
                                                                  "sharedFolders"_L1,
                                                                  Limits::MaxSharedFolders,
                                                                  &issues,
                                                                  [&issues](const QJsonObject &item, const QString &path) {
                                                                      return parseSharedFolder(item, path, &issues);
                                                                  });
    }
    if (version >= CardsFormat) {
        config.cards = readObjectList<CardConfig>(root, "cards"_L1, Limits::MaxCards, &issues, [&issues](const QJsonObject &item, const QString &path) {
            return parseCard(item, path, &issues);
        });
    }
    if (version >= SpecialistFormat) {
        config.hostShare = parseHostShare(root, &issues);
        config.watchdog = parseWatchdog(root, &issues);
        config.smbios = parseSmbios(root, version, &issues);
    }
    if (version >= EncryptionFormat) {
        config.parallelPort = root.readBool("parallelPort"_L1).value_or(false);
    }
    if (version >= QuickFormat) {
        config.isTemplate = root.readBool("template"_L1).value_or(false);
    }
    if (version >= SleepFormat) {
        parseLinks(root, config, &issues);
    }
    config.lifecycle = parseLifecycle(root, version, &issues);
    if (const std::optional<QJsonArray> array = root.readArray("extraArgs"_L1, Limits::MaxExtraArgs)) {
        for (qsizetype i = 0; i < array->size(); ++i) {
            const QJsonValue value = array->at(i);
            if (!value.isString()) {
                issues.append(ConfigIssue{indexedPath(u"$.extraArgs"_s, i), i18n("must be a string")});
                continue;
            }
            config.extraArgs.append(value.toString());
        }
    }
    root.finish();

    // Structural problems leave default values behind; validating those would only add
    // misleading follow-up messages.
    if (issues.isEmpty()) {
        issues = config.validate();
    }
    if (!issues.isEmpty()) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration is not valid."), issueTexts(issues));
    }
    return config;
}

QList<SmbiosField> smbiosFields()
{
    return {
        {1,
         {},
         "manufacturer"_L1,
         [](SmbiosConfig &c) -> QString & {
             return c.manufacturer;
         }},
        {1,
         {},
         "product"_L1,
         [](SmbiosConfig &c) -> QString & {
             return c.product;
         }},
        {1,
         {},
         "version"_L1,
         [](SmbiosConfig &c) -> QString & {
             return c.version;
         }},
        {1,
         {},
         "serial"_L1,
         [](SmbiosConfig &c) -> QString & {
             return c.serial;
         }},
        {1,
         {},
         "sku"_L1,
         [](SmbiosConfig &c) -> QString & {
             return c.sku;
         }},
        {1,
         {},
         "family"_L1,
         [](SmbiosConfig &c) -> QString & {
             return c.family;
         }},
        {0,
         "firmware"_L1,
         "vendor"_L1,
         [](SmbiosConfig &c) -> QString & {
             return c.firmware.vendor;
         }},
        {0,
         "firmware"_L1,
         "version"_L1,
         [](SmbiosConfig &c) -> QString & {
             return c.firmware.version;
         }},
        {0,
         "firmware"_L1,
         "date"_L1,
         [](SmbiosConfig &c) -> QString & {
             return c.firmware.date;
         }},
        {0,
         "firmware"_L1,
         "release"_L1,
         [](SmbiosConfig &c) -> QString & {
             return c.firmware.release;
         }},
        {2,
         "board"_L1,
         "manufacturer"_L1,
         [](SmbiosConfig &c) -> QString & {
             return c.board.manufacturer;
         }},
        {2,
         "board"_L1,
         "product"_L1,
         [](SmbiosConfig &c) -> QString & {
             return c.board.product;
         }},
        {2,
         "board"_L1,
         "version"_L1,
         [](SmbiosConfig &c) -> QString & {
             return c.board.version;
         }},
        {2,
         "board"_L1,
         "serial"_L1,
         [](SmbiosConfig &c) -> QString & {
             return c.board.serial;
         }},
        {2,
         "board"_L1,
         "asset"_L1,
         [](SmbiosConfig &c) -> QString & {
             return c.board.asset;
         }},
        {2,
         "board"_L1,
         "location"_L1,
         [](SmbiosConfig &c) -> QString & {
             return c.board.location;
         }},
        {3,
         "chassis"_L1,
         "manufacturer"_L1,
         [](SmbiosConfig &c) -> QString & {
             return c.chassis.manufacturer;
         }},
        {3,
         "chassis"_L1,
         "version"_L1,
         [](SmbiosConfig &c) -> QString & {
             return c.chassis.version;
         }},
        {3,
         "chassis"_L1,
         "serial"_L1,
         [](SmbiosConfig &c) -> QString & {
             return c.chassis.serial;
         }},
        {3,
         "chassis"_L1,
         "asset"_L1,
         [](SmbiosConfig &c) -> QString & {
             return c.chassis.asset;
         }},
        {3,
         "chassis"_L1,
         "sku"_L1,
         [](SmbiosConfig &c) -> QString & {
             return c.chassis.sku;
         }},
    };
}

namespace
{

QJsonObject smbiosToJson(SmbiosConfig smbios)
{
    QJsonObject object{{u"texts"_s, QJsonArray::fromStringList(smbios.texts)}};
    QHash<QLatin1StringView, QJsonObject> groups;
    const auto allFields = smbiosFields();
    for (const SmbiosField &field : allFields) {
        (field.group.isEmpty() ? object : groups[field.group]).insert(field.key, field.text(smbios));
    }
    for (const auto &[group, values] : groups.asKeyValueRange()) {
        object.insert(group, values);
    }
    return object;
}

} // namespace

QByteArray VmConfig::toJson() const
{
    QJsonArray portArray;
    for (const PciPort &port : machine.pciPorts) {
        portArray.append(QJsonObject{{u"id"_s, port.id}, {u"slot"_s, port.slot}, {u"function"_s, port.function}, {u"chassis"_s, port.chassis}});
    }

    QJsonArray diskArray;
    for (const DiskConfig &disk : disks) {
        QJsonObject object{
            {u"id"_s, disk.id},
            {u"bus"_s, enumName(disk.bus, DiskBusNames)},
            {u"file"_s, disk.file},
            {u"format"_s, enumName(disk.format, DiskFormatNames)},
            {u"readOnly"_s, disk.readOnly},
            {u"discard"_s, disk.discard},
            {u"cache"_s, enumName(disk.cache, DiskCacheNames)},
            {u"ssd"_s, disk.ssd},
            {u"ioThread"_s, disk.ioThread},
            {u"encrypted"_s, disk.encrypted},
        };
        if (Hardware::placeOf(disk.bus) == Hardware::Place::None) {
            object.insert(u"unit"_s, disk.unit);
        } else {
            object.insert(u"pci"_s, pciToJson(disk.pci));
        }
        if (disk.bootIndex) {
            object.insert(u"bootIndex"_s, *disk.bootIndex);
        }
        if (disk.physical) {
            object.insert(u"physical"_s, QJsonObject{{u"sizeBytes"_s, disk.physical->sizeBytes}, {u"serial"_s, disk.physical->serial}});
        }
        if (disk.limits != DiskLimits{}) {
            QJsonObject limits;
            for (const DiskLimitName &limit : DiskLimitNames) {
                limits.insert(limit.name, disk.limits.*limit.value);
            }
            object.insert(u"limits"_s, limits);
        }
        diskArray.append(object);
    }

    QJsonArray usbArray;
    for (const UsbDeviceConfig &device : usbDevices) {
        QJsonObject object{{u"id"_s, device.id}, {u"match"_s, enumName(device.match, UsbMatchNames)}, {u"name"_s, device.name}};
        if (device.match == UsbMatch::Device) {
            object.insert(u"vendor"_s, device.vendorId);
            object.insert(u"product"_s, device.productId);
            object.insert(u"serial"_s, device.serial);
        } else {
            object.insert(u"port"_s, device.port);
        }
        usbArray.append(object);
    }

    QJsonArray cardArray;
    for (const CardConfig &card : cards) {
        QJsonObject object{{u"id"_s, card.id},
                           {u"address"_s, card.address},
                           {u"vendor"_s, card.vendorId},
                           {u"product"_s, card.productId},
                           {u"name"_s, card.name},
                           {u"part"_s, card.part},
                           {u"pci"_s, pciToJson(card.pci)}};
        if (card.part) {
            object.insert(u"makeParts"_s, card.makeParts);
            object.insert(u"mac"_s, card.mac);
        } else {
            QJsonArray functions;
            for (const int function : card.functions) {
                functions.append(function);
            }
            object.insert(u"functions"_s, functions);
        }
        cardArray.append(object);
    }

    QJsonArray folderArray;
    for (const SharedFolderConfig &folder : sharedFolders) {
        folderArray.append(QJsonObject{
            {u"id"_s, folder.id},
            {u"name"_s, folder.name},
            {u"path"_s, folder.path},
            {u"readOnly"_s, folder.readOnly},
            {u"way"_s, enumName(folder.way, ShareWayNames)},
            {u"pci"_s, pciToJson(folder.pci)},
        });
    }

    QJsonArray cdromArray;
    for (const CdromConfig &cdrom : cdroms) {
        QJsonObject object{{u"id"_s, cdrom.id}, {u"unit"_s, cdrom.unit}, {u"file"_s, cdrom.file}};
        if (cdrom.bootIndex) {
            object.insert(u"bootIndex"_s, *cdrom.bootIndex);
        }
        cdromArray.append(object);
    }

    QJsonArray floppyArray;
    for (const FloppyConfig &floppy : floppies) {
        QJsonObject object{{u"id"_s, floppy.id}, {u"unit"_s, floppy.unit}, {u"file"_s, floppy.file}, {u"readOnly"_s, floppy.readOnly}};
        if (floppy.bootIndex) {
            object.insert(u"bootIndex"_s, *floppy.bootIndex);
        }
        floppyArray.append(object);
    }

    QJsonArray nicArray;
    for (const NicConfig &nic : nics) {
        QJsonObject backend{{u"type"_s, enumName(nic.backend, NicBackendNames)}};
        if (nic.backend == NicBackend::Passt) {
            QJsonArray forwardArray;
            for (const PortForward &forward : nic.forwards) {
                forwardArray.append(QJsonObject{
                    {u"protocol"_s, enumName(forward.protocol, ForwardProtocolNames)},
                    {u"hostAddress"_s, forward.hostAddress},
                    {u"hostPort"_s, forward.hostPort},
                    {u"guestPort"_s, forward.guestPort},
                });
            }
            backend.insert(u"forwards"_s, forwardArray);
        } else if (nic.backend == NicBackend::Bridge) {
            backend.insert(u"bridge"_s, nic.bridge);
            if (!nic.vhost) {
                backend.insert(u"vhost"_s, false);
            }
        } else if (nic.backend == NicBackend::Internal) {
            backend.insert(u"network"_s, nic.network);
            if (!nic.hostInterface.isEmpty()) {
                backend.insert(u"hostInterface"_s, nic.hostInterface);
            }
            portToJson(nic.port, &backend);
        }
        QJsonObject object{
            {u"id"_s, nic.id},
            {u"model"_s, enumName(nic.model, NicModelNames)},
            {u"mac"_s, nic.mac},
            {u"backend"_s, backend},
            {u"cable"_s, nic.cable},
            {u"mtu"_s, nic.mtu},
        };
        if (Hardware::placeOf(nic.model) != Hardware::Place::None) {
            object.insert(u"pci"_s, pciToJson(nic.pci));
        }
        nicArray.append(object);
    }

    QJsonArray serialArray;
    for (const SerialConfig &serial : serials) {
        QJsonObject object{{u"id"_s, serial.id}, {u"backend"_s, enumName(serial.backend, SerialBackendNames)}, {u"log"_s, serial.log}};
        if (serial.backend == SerialBackend::Host) {
            object.insert(u"device"_s, serial.device);
        }
        serialArray.append(object);
    }

    QJsonObject rngObject{{u"enabled"_s, rng.enabled}};
    if (rng.pci) {
        rngObject.insert(u"pci"_s, pciToJson(*rng.pci));
    }

    QJsonObject agentsObject{{u"spice"_s, agents.spice}, {u"qemu"_s, agents.qemu}};
    if (agents.pci) {
        agentsObject.insert(u"pci"_s, pciToJson(*agents.pci));
    }

    QJsonObject machineObject{
        {u"chipset"_s, enumName(machine.chipset, ChipsetNames)},
        {u"version"_s, machine.version},
        {u"accel"_s, enumName(machine.accel, AccelNames)},
        {u"firmware"_s, enumName(machine.firmware, FirmwareNames)},
        {u"clock"_s, enumName(machine.clock, ClockBaseNames)},
        {u"pciPorts"_s, portArray},
    };
    if (machine.pciBridge) {
        machineObject.insert(u"pciBridge"_s, *machine.pciBridge);
    }
    machineObject.insert(u"iommu"_s, enumName(machine.iommu, IommuNames));
    if (machine.generationId) {
        machineObject.insert(u"generationId"_s, machine.generationId->toString(QUuid::WithoutBraces));
    }

    QJsonArray featureArray;
    for (const CpuFeature &feature : cpu.features) {
        featureArray.append(QJsonObject{{u"name"_s, feature.name}, {u"enabled"_s, feature.enabled}});
    }
    QJsonArray hostCpuArray;
    for (const int number : hostShare.cpus) {
        hostCpuArray.append(number);
    }
    QJsonObject watchdogObject{{u"enabled"_s, watchdog.enabled}, {u"action"_s, enumName(watchdog.action, WatchdogActionNames)}};
    if (watchdog.pci) {
        watchdogObject.insert(u"pci"_s, pciToJson(*watchdog.pci));
    }

    QJsonObject vsockObject{{u"number"_s, vsock.number}};
    if (vsock.pci) {
        vsockObject.insert(u"pci"_s, pciToJson(*vsock.pci));
    }
    QJsonObject cardObject{{u"source"_s, enumName(smartcard.source, CardSourceNames)},
                           {u"folder"_s, smartcard.folder},
                           {u"certificates"_s, QJsonArray::fromStringList(smartcard.certificates)}};
    if (smartcard.pci) {
        cardObject.insert(u"pci"_s, pciToJson(*smartcard.pci));
    }
    QJsonObject blockObject{{u"name"_s, memoryBlock.name}, {u"sizeMiB"_s, memoryBlock.sizeMiB}};
    if (memoryBlock.pci) {
        blockObject.insert(u"pci"_s, pciToJson(*memoryBlock.pci));
    }

    QJsonObject soundObject{{u"model"_s, enumName(sound.model, SoundModelNames)},
                            {u"output"_s, enumName(sound.output, SoundOutputNames)},
                            {u"microphone"_s, sound.microphone}};
    if (sound.pci) {
        soundObject.insert(u"pci"_s, pciToJson(*sound.pci));
    }

    QJsonObject memoryObject{{u"sizeMiB"_s, memory.sizeMiB}, {u"maximumMiB"_s, memory.maximumMiB}};
    if (memory.balloon) {
        memoryObject.insert(u"balloon"_s, pciToJson(*memory.balloon));
    }

    QJsonObject root{
        {u"formatVersion"_s, formatVersion},
        {u"uuid"_s, uuid.toString(QUuid::WithoutBraces)},
        {u"name"_s, name},
        {u"description"_s, description},
        {u"os"_s, os},
        {u"created"_s, created.toUTC().toString(Qt::ISODate)},
        {u"revision"_s, revision},
        {u"machine"_s, machineObject},
        {u"tpm"_s, QJsonObject{{u"enabled"_s, tpm.enabled}}},
        {u"cpu"_s,
         QJsonObject{
             {u"model"_s, enumName(cpu.model, CpuModelNames)},
             {u"hyperv"_s, cpu.hyperv},
             {u"sockets"_s, cpu.sockets},
             {u"cores"_s, cpu.cores},
             {u"threads"_s, cpu.threads},
             {u"numa"_s, cpu.numa},
             {u"inUse"_s, cpu.inUse},
             {u"features"_s, featureArray},
             {u"hypervFunctions"_s, QJsonArray::fromStringList(cpu.hypervFunctions)},
         }},
        {u"memory"_s, memoryObject},
        {u"disks"_s, diskArray},
        {u"cdroms"_s, cdromArray},
        {u"floppies"_s, floppyArray},
        {u"nics"_s, nicArray},
        {u"serials"_s, serialArray},
        {u"rng"_s, rngObject},
        {u"guestAgents"_s, agentsObject},
        {u"video"_s,
         QJsonObject{{u"model"_s, enumName(video.model, VideoModelNames)},
                     {u"screens"_s, video.screens},
                     {u"acceleration"_s, video.acceleration},
                     {u"renderCard"_s, video.renderCard}}},
        {u"sound"_s, soundObject},
        {u"input"_s,
         QJsonObject{{u"tablet"_s, input.tablet},
                     {u"usbController"_s, enumName(input.usbController, UsbControllerNames)},
                     {u"usbPorts"_s, input.usbPorts},
                     {u"keyboardLayout"_s, input.keyboardLayout}}},
        {u"usbDevices"_s, usbArray},
        {u"cards"_s, cardArray},
        {u"sharedFolders"_s, folderArray},
        {u"hostShare"_s, QJsonObject{{u"limitPercent"_s, hostShare.limitPercent}, {u"cpus"_s, hostCpuArray}}},
        {u"watchdog"_s, watchdogObject},
        {u"spiceScreen"_s, spiceScreen},
        {u"vsock"_s, vsockObject},
        {u"memoryBlock"_s, blockObject},
        {u"smartcard"_s, cardObject},
        {u"smbios"_s, smbiosToJson(smbios)},
        {u"parallelPort"_s, parallelPort},
        {u"template"_s, isTemplate},
        {u"lifecycle"_s,
         QJsonObject{
             {u"autostart"_s, lifecycle.autostart},
             {u"shutdownTimeoutSec"_s, lifecycle.shutdownTimeoutSec},
             {u"startOrder"_s, lifecycle.startOrder},
             {u"startDelaySec"_s, lifecycle.startDelaySec},
             {u"protected"_s, lifecycle.isProtected},
             {u"pauseAtSleep"_s, lifecycle.pauseAtSleep},
             {u"autoSnapshots"_s, QJsonObject{{u"schedule"_s, toString(lifecycle.autoSnapshots.schedule)}, {u"keep"_s, lifecycle.autoSnapshots.keep}}},
         }},
        {u"extraArgs"_s, QJsonArray::fromStringList(extraArgs)},
    };
    if (uefi) {
        root.insert(u"uefi"_s,
                    QJsonObject{
                        {u"secureBoot"_s, uefi->secureBoot},
                        {u"variables"_s, uefi->variables},
                        {u"format"_s, enumName(uefi->format, DiskFormatNames)},
                        {u"sizeBytes"_s, uefi->sizeBytes},
                    });
    }
    if (scsiController) {
        root.insert(u"scsi"_s, QJsonObject{{u"pci"_s, pciToJson(*scsiController)}});
    }
    if (!scsiCards.isEmpty()) {
        QJsonArray scsiArray;
        for (const ScsiCard &card : scsiCards) {
            scsiArray.append(QJsonObject{{u"model"_s, enumName(card.model, DiskBusNames)}, {u"pci"_s, pciToJson(card.pci)}});
        }
        root.insert(u"scsiCards"_s, scsiArray);
    }
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

QList<ConfigIssue> VmConfig::validate() const
{
    return Validator(*this).run();
}

Status VmConfig::check() const
{
    const QList<ConfigIssue> issues = validate();
    if (!issues.isEmpty()) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration is not valid."), issueTexts(issues));
    }
    return {};
}

} // namespace PlasmaVm
