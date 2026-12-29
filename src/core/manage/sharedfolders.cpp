// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "manage/sharedfolders.h"

#include <KLocalizedString>

#include <QDir>
#include <QFileInfo>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm::SharedFolders
{

QString suggestedName(const QString &path, const QList<SharedFolderConfig> &present)
{
    QString base;
    const QString last = QFileInfo(path).fileName();
    for (const QChar c : last) {
        const bool plain = c.unicode() < 0x80 && (c.isLetterOrNumber() || ((c == u'.' || c == u'-' || c == u'_') && !base.isEmpty()));
        if (plain) {
            base += c;
        } else if (!base.isEmpty() && !base.endsWith(u'-')) {
            base += u'-';
        }
    }
    while (base.endsWith(u'-')) {
        base.chop(1);
    }
    base = base.isEmpty() ? u"shared"_s : base.left(28);
    QString name = base;
    for (int number = 2; std::ranges::contains(present, name, &SharedFolderConfig::name); ++number) {
        name = base + u'-' + QString::number(number);
    }
    return name;
}

QString question(const QString &path, const Inventory &inventory)
{
    // The real folder counts, whatever the links on the way are called.
    const QFileInfo info(path);
    const QString real = info.exists() ? info.canonicalFilePath() : QDir::cleanPath(path);
    const auto realOf = [](const QString &other) {
        return QFileInfo::exists(other) ? QFileInfo(other).canonicalFilePath() : QDir::cleanPath(other);
    };
    const auto holds = [&](const QString &other) {
        const QString inner = realOf(other);
        return real == u"/"_s || inner == real || inner.startsWith(real + u'/');
    };
    QStringList vms;
    for (const KnownVm &vm : inventory.discovery.vms) {
        vms.append(vm.folder);
    }
    if (real == u"/"_s) {
        return i18n("This shares all files of this computer that you can read with the virtual machine. Do you want that?");
    }
    if (holds(QDir::homePath())) {
        return i18n("This shares your whole home folder with the virtual machine, with your passwords, keys and mail. Do you want that?");
    }
    if (std::ranges::any_of(inventory.registry.locations(), holds) || std::ranges::any_of(vms, holds)) {
        return i18n(
            "Your virtual machines are in this folder. A virtual machine that can write there can change or destroy the others, and itself. Do you want that?");
    }
    if (std::ranges::any_of(vms, [&](const QString &vm) {
            return real.startsWith(realOf(vm) + u'/');
        })) {
        return i18n("This folder is a part of a virtual machine. A virtual machine that can write there can change or destroy it. Do you want that?");
    }
    return {};
}

QString mountCommand(const SharedFolderConfig &folder)
{
    if (folder.way == ShareWay::NineP) {
        return u"mount -t 9p -o trans=virtio,version=9p2000.L,msize=262144 %1 /mnt"_s.arg(folder.name);
    }
    return u"mount -t virtiofs %1 /mnt"_s.arg(folder.name);
}

QString fstabLine(const SharedFolderConfig &folder)
{
    const QString access = folder.readOnly ? u"ro"_s : u"rw"_s;
    if (folder.way == ShareWay::NineP) {
        return u"%1 /mnt 9p trans=virtio,version=9p2000.L,msize=262144,%2,nofail 0 0"_s.arg(folder.name, access);
    }
    return u"%1 /mnt virtiofs %2,nofail 0 0"_s.arg(folder.name, access);
}

QString windowsText(const SharedFolderConfig &folder)
{
    if (folder.way == ShareWay::NineP) {
        return i18n("Microsoft Windows cannot use a folder that is shared with 9p. Choose virtiofs.");
    }
    return i18n(
        "Microsoft Windows 8 and later: install the VirtIO drivers and WinFsp (https://winfsp.dev), and start the service \"VirtIO-FS Service\". The folder "
        "then gets a drive letter. That service shows one folder; for more of them, see the documentation of the VirtIO drivers.");
}

} // namespace PlasmaVm::SharedFolders
