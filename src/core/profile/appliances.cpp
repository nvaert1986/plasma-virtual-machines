// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "profile/appliances.h"

#include "unattended/isowriter.h"

#include <KLocalizedString>

#include <QDateTime>
#include <QFile>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr qint64 GiB = 1024LL * 1024 * 1024;
constexpr qsizetype MaxConfigBytes = 8LL * 1024 * 1024;
constexpr qsizetype MaxLicenceBytes = 64LL * 1024;

OsEntry entry(const QString &id, const QString &name, const QString &vendor, OsFamily family, qint64 memoryMiB, int cpus, qint64 diskBytes)
{
    OsEntry os;
    os.id = id;
    os.name = name;
    os.vendor = vendor;
    // Each is a product of its own in the list.
    os.distro = id;
    os.family = family;
    os.memoryMiB = memoryMiB;
    os.cpus = cpus;
    os.diskBytes = diskBytes;
    os.memoryIsRecommended = true;
    os.diskIsRecommended = true;
    os.virtioDisk = true;
    return os;
}

bool isText(const QByteArray &data)
{
    return data.isValidUtf8() && std::ranges::none_of(data, [](char character) {
               return static_cast<unsigned char>(character) < 0x20 && character != '\n' && character != '\r' && character != '\t';
           });
}

} // namespace

Status FortiGateStart::check() const
{
    if (config.isEmpty() && licence.isEmpty()) {
        return fail(ErrorCode::Usage, i18n("Nothing is filled in."));
    }
    if (config.size() > MaxConfigBytes || !isText(config)) {
        return fail(ErrorCode::Usage, i18n("The configuration is not a text, or too large."));
    }
    // A backup begins with a comment, and commands with "config".
    if (!config.isEmpty() && !config.contains("config ")) {
        return fail(ErrorCode::Usage, i18n("The configuration has no command \"config\", so it is not one of FortiOS."));
    }
    if (licence.size() > MaxLicenceBytes || !isText(licence) || (!licence.isEmpty() && !licence.contains("LICENSE"))) {
        return fail(ErrorCode::Usage, i18n("The licence is not one for a FortiGate-VM."));
    }
    return {};
}

Result<QByteArray> FortiGateStart::disc() const
{
    if (const Status valid = check(); !valid) {
        return fail(valid.error());
    }
    // The places and the name of the disc are those of the "config drive" of OpenStack, which FortiOS looks for.
    QList<IsoWriter::File> files;
    if (!config.isEmpty()) {
        files.append({.name = u"openstack/latest/user_data"_s, .content = config});
    }
    if (!licence.isEmpty()) {
        files.append({.name = u"openstack/content/0000"_s, .content = licence});
    }
    return IsoWriter::make(u"config-2"_s, files, QDateTime::currentDateTimeUtc());
}

namespace Appliances
{

const QList<Appliance> &all()
{
    static const QList<Appliance> list{
        Appliance{
            .os = entry(u"fortigate"_s, u"FortiGate-VM"_s, u"Fortinet"_s, OsFamily::Linux, 2048, 1, 30 * GiB),
            .nics = 3,
            .firstConfig = Appliance::FirstConfig::FortiGate,
            .note = i18n("Import the disk image for KVM from Fortinet, and add a second empty disk for the logs. A trial works with one processor and 2 GiB of "
                         "memory at most. First Start in the menu gives it a configuration and a licence before it starts for the first time.")},
        Appliance{.os = entry(u"opnsense"_s, u"OPNsense"_s, u"Deciso"_s, OsFamily::Bsd, 4096, 2, 20 * GiB),
                  .nics = 2,
                  .note = i18n("Log in as \"installer\" with the password \"opnsense\" to install it. It cannot read a first configuration from a disk of this "
                               "application: restore a backup in its web pages. The first network card is WAN or LAN as you choose in its console.")},
        Appliance{
            .os = entry(u"routeros"_s, u"MikroTik RouterOS (CHR)"_s, u"MikroTik"_s, OsFamily::Linux, 512, 1, 1 * GiB),
            .nics = 2,
            .note = i18n(
                "Import the raw disk image of the Cloud Hosted Router. Log in as \"admin\" without a password. It cannot read a first configuration from a "
                "disk: send it over the network, or type it in the console.")},
        Appliance{
            .os = entry(u"vyos"_s, u"VyOS"_s, u"VyOS"_s, OsFamily::Linux, 4096, 2, 10 * GiB),
            .nics = 2,
            .isCloudImage = true,
            .note = i18n(
                "Log in as \"vyos\" with the password \"vyos\", and type \"install image\". Only images of VyOS with cloud-init read a first configuration "
                "from a disk, not the ISO file.")},
    };
    return list;
}

const Appliance *find(const QString &osId)
{
    const QList<Appliance> &list = all();
    const auto found = std::ranges::find_if(list, [&osId](const Appliance &one) {
        return one.os.id == osId;
    });
    return found == list.cend() ? nullptr : &*found;
}

QString detect(const QString &isoPath)
{
    QFile file(isoPath);
    return file.open(QIODevice::ReadOnly) ? detect(&file) : QString();
}

QString detect(QIODevice *device)
{
    constexpr qint64 FirstVolume = 16LL * 2048;
    if (!device->seek(FirstVolume)) {
        return {};
    }
    const QByteArray volume = device->read(2048);
    if (volume.size() != 2048 || !volume.startsWith(QByteArrayView("\1CD001", 6))) {
        return {};
    }
    const QString label = QString::fromLatin1(volume.sliced(40, 32)).trimmed();
    if (label.startsWith("OPNSENSE"_L1, Qt::CaseInsensitive)) {
        return u"opnsense"_s;
    }
    return label.startsWith("VyOS"_L1, Qt::CaseInsensitive) ? u"vyos"_s : QString();
}

} // namespace Appliances

} // namespace PlasmaVm
