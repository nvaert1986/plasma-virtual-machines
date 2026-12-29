// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "filekinds.h"

#include <KFileItem>

#include <QMimeType>
#include <QUuid>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm::FileKinds
{

namespace
{

bool isOneOf(const KFileItem &item, std::initializer_list<QLatin1StringView> types)
{
    const QMimeType type = item.determineMimeType();
    return std::ranges::any_of(types, [&type](QLatin1StringView name) {
        return type.inherits(QString(name));
    });
}

} // namespace

bool isIso(const KFileItem &item)
{
    return item.isFile() && isOneOf(item, {"application/vnd.efi.iso"_L1, "application/x-cd-image"_L1, "application/x-iso9660-image"_L1});
}

bool isDiskImage(const KFileItem &item)
{
    if (!item.isFile()) {
        return false;
    }
    if (isOneOf(item,
                {"application/x-qemu-disk"_L1,
                 "application/x-vdi-disk"_L1,
                 "application/x-vmdk-disk"_L1,
                 "application/x-vhd-disk"_L1,
                 "application/x-vhdx-disk"_L1})) {
        return true;
    }
    // A VHD of fixed size begins with the content of the disk, and its name is also that of VHDL source, which is
    // never that large.
    constexpr KIO::filesize_t Smallest = 3ULL * 1024 * 1024;
    return item.name().endsWith(".vhd"_L1, Qt::CaseInsensitive) && item.size() >= Smallest && item.size() % 512 == 0;
}

bool isMachine(const KFileItem &item)
{
    if (!item.isFile()) {
        return false;
    }
    const QString name = item.name();
    // Hyper-V of Microsoft Windows Server 2012 R2 and older. Its files have an identity as name; other XML has nothing to do here.
    if (name.endsWith(".xml"_L1, Qt::CaseInsensitive)) {
        return !QUuid::fromString(name.chopped(4)).isNull();
    }
    // Most of them have no type of their own.
    return std::ranges::any_of(std::initializer_list{".pvm"_L1, ".ova"_L1, ".ovf"_L1, ".vmx"_L1, ".vmcx"_L1, ".vbox"_L1}, [&name](QLatin1StringView ending) {
        return name.endsWith(ending, Qt::CaseInsensitive);
    });
}

QString pathOf(const KFileItem &item)
{
    const QUrl url = item.mostLocalUrl();
    return url.isLocalFile() ? url.toLocalFile() : QString();
}

} // namespace PlasmaVm::FileKinds
