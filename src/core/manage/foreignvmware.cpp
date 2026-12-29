// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "manage/foreignvm.h"

#include <KLocalizedString>

#include <QHash>
#include <QMap>
#include <QRegularExpression>

#include <tuple>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr qsizetype MaxLines = 20000;
constexpr qsizetype MaxValueLength = 4000;

/// The lines `name = "value"` of a `.vmx` file, with the names in lower case.
class Settings
{
public:
    explicit Settings(const QByteArray &data)
    {
        static const QRegularExpression line(u"^[ \\t]*([A-Za-z0-9_.:]{1,200})[ \\t]*=[ \\t]*\"([^\"\\r\\n]*)\"[ \\t]*\\r?$"_s,
                                             QRegularExpression::MultilineOption);
        const bool isUtf8 = data.left(4096).toLower().contains(".encoding = \"utf-8\"") || data.isValidUtf8();
        const QString text = isUtf8 ? QString::fromUtf8(data) : QString::fromLatin1(data);
        auto matches = line.globalMatch(text);
        while (matches.hasNext() && m_values.size() < MaxLines) {
            const QRegularExpressionMatch match = matches.next();
            m_values.insert(match.captured(1).toLower(), decoded(match.captured(2).left(MaxValueLength)));
        }
    }

    [[nodiscard]] QString value(const QString &name) const
    {
        return m_values.value(name.toLower());
    }
    [[nodiscard]] bool isOn(const QString &name) const
    {
        return value(name).compare("true"_L1, Qt::CaseInsensitive) == 0;
    }
    [[nodiscard]] bool isOff(const QString &name) const
    {
        return value(name).compare("false"_L1, Qt::CaseInsensitive) == 0;
    }
    [[nodiscard]] qint64 number(const QString &name, qint64 otherwise) const
    {
        bool ok = false;
        const qint64 number = value(name).toLongLong(&ok);
        return ok && number >= 0 ? number : otherwise;
    }
    /// In small letters.
    [[nodiscard]] QStringList names() const
    {
        return m_values.keys();
    }
    [[nodiscard]] bool isEmpty() const
    {
        return m_values.isEmpty();
    }

private:
    /// `|0A` stands for a character that cannot be in the file.
    static QString decoded(const QString &text)
    {
        QString result;
        for (qsizetype i = 0; i < text.size(); ++i) {
            bool ok = false;
            const int code = text.at(i) == u'|' && i + 2 < text.size() ? text.sliced(i + 1, 2).toInt(&ok, 16) : 0;
            if (ok && code > 0) {
                result.append(QChar(code));
                i += 2;
            } else {
                result.append(text.at(i));
            }
        }
        return result;
    }

    QHash<QString, QString> m_values;
};

QString scsiName(const QString &device, bool is64Bit)
{
    static const QHash<QString, QString> known{
        {u"lsilogic"_s, u"LsiLogic"_s},
        {u"lsisas1068"_s, u"LsiLogicSas"_s},
        {u"pvscsi"_s, u"PVSCSI"_s},
        {u"buslogic"_s, u"BusLogic"_s},
    };
    return device.isEmpty() ? (is64Bit ? u"LsiLogic"_s : u"BusLogic"_s) : known.value(device.toLower(), device);
}

void readDrives(const Settings &settings, bool is64Bit, ForeignVm &vm)
{
    static const QStringList buses{u"ide"_s, u"sata"_s, u"scsi"_s, u"nvme"_s};
    static const QRegularExpression expression(u"\\A(ide|sata|scsi|nvme)([0-9]{1,2}):([0-9]{1,3})\\.present\\z"_s);
    // From the file, because the number of units on a card differs per version. Sorted by bus, card and unit.
    QMap<std::tuple<qsizetype, int, int>, QString> places;
    const QStringList names = settings.names();
    for (const QString &name : names) {
        if (const QRegularExpressionMatch match = expression.match(name); match.hasMatch() && settings.isOn(name)) {
            places.insert({buses.indexOf(match.captured(1)), match.captured(2).toInt(), match.captured(3).toInt()}, name.chopped(8));
        }
    }
    for (auto place = places.cbegin(); place != places.cend(); ++place) {
        const auto [bus, card, unit] = place.key();
        const QString controller = bus == 0 ? u"PIIX4"_s
            : bus == 1                      ? u"AHCI"_s
            : bus == 3                      ? u"NVMe"_s
                                            : scsiName(settings.value(u"scsi%1.virtualDev"_s.arg(card)), is64Bit);
        const QString file = settings.value(*place + u".fileName"_s);
        if (settings.value(*place + u".deviceType"_s).contains("cdrom"_L1, Qt::CaseInsensitive)) {
            ++vm.cdDrives;
        } else if (!file.isEmpty()) {
            vm.disks.append({controller, card, unit, ForeignVm::fileName(file)});
        }
    }
}

ForeignVm::Nic readNic(const Settings &settings, const QString &key, bool is64Bit)
{
    ForeignVm::Nic nic;
    nic.type = settings.value(key + u".virtualDev"_s);
    if (nic.type.isEmpty()) {
        nic.type = is64Bit ? u"e1000"_s : u"vlance"_s;
    }
    const QString own = settings.value(key + u".address"_s);
    nic.mac = own.isEmpty() ? settings.value(key + u".generatedAddress"_s) : own;
    nic.mac.remove(u':').remove(u'-');
    nic.cable = !settings.isOff(key + u".startConnected"_s);
    nic.network = settings.value(key + u".networkName"_s);
    const QString connection = settings.value(key + u".connectionType"_s).toLower();
    // These networks have a number, of which two have a fixed meaning.
    const QString network = settings.value(key + u".vnet"_s);
    const bool isCustom = connection == "custom"_L1;
    if (connection == "nat"_L1 || (isCustom && network.endsWith("vmnet8"_L1, Qt::CaseInsensitive))) {
        nic.link = ForeignVm::Link::Nat;
    } else if (connection == "hostonly"_L1 || (isCustom && !network.endsWith("vmnet0"_L1, Qt::CaseInsensitive))) {
        nic.link = ForeignVm::Link::HostOnly;
        nic.network = network.isEmpty() ? u"VMnet1"_s : network;
    } else {
        nic.link = ForeignVm::Link::Bridged;
        nic.network = nic.network.isEmpty() ? u"VMnet0"_s : nic.network;
    }
    return nic;
}

} // namespace

QString ForeignVm::systemOfVmware(const QString &guest)
{
    QString type = guest.toLower();
    // `windows9-64` in a `.vmx` file is `windows9_64Guest` in an OVF file, and `windows9Server64Guest` is a server.
    static const QRegularExpression ending(u"[-_]?(64)?(guest)?\\z"_s);
    type.remove(ending);
    // The first that matches counts.
    static const QList<std::pair<QLatin1StringView, QLatin1StringView>> known{
        {"windows2022srvnext"_L1, "win2k25"_L1},
        {"windows2019srvnext"_L1, "win2k22"_L1},
        {"windows2019srv"_L1, "win2k19"_L1},
        {"windows9server"_L1, "win2k16"_L1},
        {"windows8server"_L1, "win2k12"_L1},
        {"windows7server"_L1, "win2k8r2"_L1},
        {"winlonghorn"_L1, "win2k8"_L1},
        {"windows9srv"_L1, "win2k16"_L1},
        {"windows8srv"_L1, "win2k12"_L1},
        {"windows7srv"_L1, "win2k8r2"_L1},
        {"longhorn"_L1, "win2k8"_L1},
        {"winnet"_L1, "win2k3"_L1},
        {"windows11"_L1, "win11"_L1},
        {"windows9"_L1, "win10"_L1},
        {"windows8"_L1, "win8.1"_L1},
        {"windows7"_L1, "win7"_L1},
        {"winvista"_L1, "winvista"_L1},
        {"winxp"_L1, "winxp"_L1},
        {"win2000"_L1, "win2k"_L1},
        {"winnt"_L1, "winnt4.0"_L1},
        {"winme"_L1, "winme"_L1},
        {"win98"_L1, "win98"_L1},
        {"win95"_L1, "win95"_L1},
        {"win31"_L1, "win3.1"_L1},
        {"dos"_L1, "msdos6.22"_L1},
        {"sles"_L1, "suse"_L1},
    };
    for (const auto &[start, id] : known) {
        if (type.startsWith(start)) {
            return id;
        }
    }
    return type;
}

QString ForeignVm::fileName(const QString &path)
{
    const QString name = path.sliced(std::max(path.lastIndexOf(u'/'), path.lastIndexOf(u'\\')) + 1);
    return name == "."_L1 || name == ".."_L1 ? QString() : name;
}

Result<ForeignVm> ForeignVm::fromVmx(const QByteArray &data)
{
    const Settings settings(data);
    // Programs of VMware can hide the settings behind a password.
    if (!settings.value(u"encryption.data"_s).isEmpty()) {
        return fail(ErrorCode::WrongState, i18n("The virtual machine is encrypted by VMware. Remove the encryption there first."));
    }
    if (settings.isEmpty() || (settings.value(u"config.version"_s).isEmpty() && settings.value(u"virtualHW.version"_s).isEmpty())) {
        return fail(ErrorCode::InvalidConfig, i18n("The file does not describe a virtual machine."));
    }
    if (!settings.value(u"checkpoint.vmState"_s).isEmpty()) {
        return fail(ErrorCode::WrongState, i18n("The virtual machine is suspended, which only VMware can use. Start it there and shut it down."));
    }
    ForeignVm vm;
    vm.program = Program::VMware;
    vm.name = settings.value(u"displayName"_s);
    vm.description = settings.value(u"annotation"_s);
    const QString guest = settings.value(u"guestOS"_s);
    const bool is64Bit = guest.endsWith("-64"_L1);
    vm.osType = systemOfVmware(guest);
    vm.cpus = static_cast<int>(std::min<qint64>(settings.number(u"numvcpus"_s, 1), 1024));
    vm.memoryMiB = std::min<qint64>(settings.number(u"memsize"_s, 256), qint64{1024} * 1024 * 1024);
    vm.efi = settings.value(u"firmware"_s).startsWith("efi"_L1, Qt::CaseInsensitive);
    vm.secureBoot = vm.efi && settings.isOn(u"uefi.secureBoot.enabled"_s);
    vm.tpm = settings.isOn(u"vtpm.present"_s) || !settings.value(u"managedVM.autoAddVTPM"_s).isEmpty();
    // It has the older chipset, but the newer one is what goes well with UEFI.
    vm.ich9 = vm.efi;
    // VMware gives Microsoft Windows the time of the clock on the wall, and other systems UTC.
    vm.localTime = guest.startsWith("win"_L1, Qt::CaseInsensitive) || guest.startsWith("longhorn"_L1, Qt::CaseInsensitive);
    vm.screens = static_cast<int>(std::clamp<qint64>(settings.number(u"svga.numDisplays"_s, 1), 1, 16));
    if (settings.isOn(u"sound.present"_s)) {
        const QString card = settings.value(u"sound.virtualDev"_s).toLower();
        vm.sound = card == "hdaudio"_L1 ? u"HDA"_s : card == "sb16"_L1 ? u"SB16"_s : u"AC97"_s;
    }
    readDrives(settings, is64Bit, vm);
    vm.floppy = settings.isOn(u"floppy0.present"_s) || settings.isOn(u"floppy1.present"_s);
    for (int port = 0; port < 4; ++port) {
        const QString key = u"serial%1"_s.arg(port);
        // One of them is only there for printing.
        if (settings.isOn(key + u".present"_s) && settings.value(key + u".fileType"_s) != "thinprint"_L1) {
            ++vm.serialPorts;
        }
    }
    for (int card = 0; card < 10; ++card) {
        const QString key = u"ethernet%1"_s.arg(card);
        if (settings.isOn(key + u".present"_s)) {
            vm.nics.append(readNic(settings, key, is64Bit));
        }
    }
    for (int folder = 0; folder < 64; ++folder) {
        const QString key = u"sharedFolder%1"_s.arg(folder);
        if (settings.isOn(key + u".present"_s)) {
            vm.sharedFolders.append(settings.value(key + u".hostPath"_s));
        }
    }
    return vm;
}

} // namespace PlasmaVm
