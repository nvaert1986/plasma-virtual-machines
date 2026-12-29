// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "unattended/linuxmedia.h"

#include <KLocalizedString>

#include <QFile>
#include <QRegularExpression>
#include <QtEndian>

using namespace Qt::StringLiterals;

namespace PlasmaVm::LinuxMedia
{

namespace
{

constexpr qint64 Sector = 2048;
/// The boot loader of Debian needs about 4 MiB.
constexpr qsizetype MaxBootBytes = 16LL * 1024 * 1024;
constexpr char EfiPlatform = '\xef';

QByteArray readAt(QIODevice *device, qint64 offset, qsizetype size)
{
    if (offset < 0 || !device->seek(offset)) {
        return {};
    }
    QByteArray data = device->read(size);
    return data.size() == size ? data : QByteArray();
}

quint32 number(const QByteArray &data, qsizetype offset)
{
    return qFromLittleEndian<quint32>(data.constData() + offset);
}

/// The image for UEFI in the table of what a disc starts (El Torito).
QByteArray efiImage(QIODevice *device)
{
    const QByteArray record = readAt(device, 17 * Sector, Sector);
    if (!record.startsWith(QByteArrayView("\0CD001\1EL TORITO SPECIFICATION", 30))) {
        return {};
    }
    const QByteArray table = readAt(device, number(record, 71) * Sector, Sector);
    if (table.size() != Sector || table.at(0) != 1 || table.at(30) != '\x55' || table.at(31) != '\xaa') {
        return {};
    }
    const auto entryAt = [&](qsizetype offset) -> QByteArray {
        // Can be started, without pretending to be a floppy or a hard disk.
        if (table.at(offset) != '\x88' || (static_cast<quint8>(table.at(offset + 1)) & 0x0fU) != 0) {
            return {};
        }
        const qsizetype size = 512LL * qFromLittleEndian<quint16>(table.constData() + offset + 6);
        return size > 0 && size <= MaxBootBytes ? readAt(device, number(table, offset + 8) * Sector, size) : QByteArray();
    };
    if (table.at(1) == EfiPlatform) {
        return entryAt(32);
    }
    // More entries, each with a header before it.
    qsizetype offset = 64;
    while (offset + 64 <= table.size() && (table.at(offset) == '\x90' || table.at(offset) == '\x91')) {
        const auto entries = qFromLittleEndian<quint16>(table.constData() + offset + 2);
        if (table.at(offset + 1) == EfiPlatform && entries > 0) {
            return entryAt(offset + 32);
        }
        offset += 32 * (1 + static_cast<qsizetype>(entries));
    }
    return {};
}

} // namespace

Result<LinuxMedium> readIso(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return fail(ErrorCode::Io, i18n("Cannot read %1: %2", path, file.errorString()));
    }
    return read(&file);
}

Result<LinuxMedium> read(QIODevice *device)
{
    static const QRegularExpression debian(u"^Debian ([a-z0-9.]{1,20}) amd64 (?:n|1)\\z"_s);
    static const QRegularExpression fedora(u"^Fedora-[ES]-dvd-x86_64-([0-9]{2,3})\\z"_s);
    const QByteArray volume = readAt(device, 16 * Sector, Sector);
    if (!volume.startsWith(QByteArrayView("\1CD001\1", 7))) {
        return fail(ErrorCode::Usage, i18n("This is no ISO file."));
    }
    const QString label = QString::fromLatin1(volume.sliced(40, 32)).trimmed();
    LinuxMedium medium;
    if (const QRegularExpressionMatch match = fedora.match(label); match.hasMatch()) {
        medium.family = LinuxMedium::Family::Fedora;
        medium.name = u"Fedora "_s + match.captured(1);
        return medium;
    }
    const QRegularExpressionMatch match = debian.match(label);
    if (!match.hasMatch()) {
        return fail(ErrorCode::Usage, i18n("Only the installers of Debian and Fedora for 64-bit PCs can work without questions, not their live systems."));
    }
    medium.name = u"Debian "_s + match.captured(1);
    medium.bootImage = efiImage(device);
    if (medium.bootImage.isEmpty()) {
        return fail(ErrorCode::Usage, i18n("This ISO file of Debian cannot start a computer with UEFI."));
    }
    return medium;
}

} // namespace PlasmaVm::LinuxMedia
