// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "notify/notifications.h"

#include "config/vmstore.h"

#include <KFormat>
#include <KLocalizedString>

#include <QFileInfo>
#include <QStorageInfo>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

bool wasOn(const VmEntry &entry)
{
    return entry.state() == VmState::Running || entry.state() == VmState::Paused || entry.state() == VmState::Stopping;
}

/// The end of the run that was going on at @p before, when it ended by itself and not well.
bool endedBadly(const VmEntry &before, const VmEntry &after)
{
    if (!before.status || !wasOn(before) || after.state() != VmState::Stopped || !after.status || !after.status->lastExit) {
        return false;
    }
    const LastExit &end = *after.status->lastExit;
    return end != before.status->lastExit && end.reason == LastExit::Reason::Unrequested && !end.clean();
}

} // namespace

QList<Notification> NotificationRules::compare(const VmSnapshot &before, const VmSnapshot &after)
{
    QList<Notification> found;
    for (const VmEntry &entry : after.entries) {
        const auto old = std::ranges::find_if(before.entries, [&entry](const VmEntry &other) {
            return other.vm.folder == entry.vm.folder;
        });
        if (old == before.entries.cend() || !old->status || !entry.status || !entry.vm.config) {
            continue;
        }
        const QString &name = entry.vm.config->name;
        const QString &folder = entry.vm.folder;
        if (endedBadly(*old, entry)) {
            found.append({.kind = Notification::Kind::VmFailed,
                          .title = i18nc("@title %1 is the name of a virtual machine", "%1 stopped", name),
                          .text = i18n("The virtual machine ended because of a fault."),
                          .folder = folder});
            continue;
        }
        if (old->status->installation && old->status->isInstalling() && !entry.status->isInstalling()) {
            found.append({.kind = Notification::Kind::Installed,
                          .title = i18nc("@title %1 is the name of a virtual machine", "%1 is ready", name),
                          .text = i18n("%1 is installed.", old->status->installation->system),
                          .folder = folder});
            continue;
        }
        // The word that QEMU has for a guest that stands still, when nobody paused it.
        const QString &state = entry.status->guestStatus;
        if (state.isEmpty() || state == old->status->guestStatus) {
            continue;
        }
        if (state == "io-error"_L1) {
            found.append({.kind = Notification::Kind::DiskError,
                          .title = i18nc("@title %1 is the name of a virtual machine", "%1 is paused", name),
                          .text = i18n("A disk of the virtual machine cannot be written. Often the drive with its image is full. Make space and resume it."),
                          .folder = folder});
        } else if (state == "internal-error"_L1) {
            found.append({.kind = Notification::Kind::VmFailed,
                          .title = i18nc("@title %1 is the name of a virtual machine", "%1 stands still", name),
                          .text = i18n("The virtual machine cannot go on because of a fault. Only a reset or turning it off helps."),
                          .folder = folder});
        }
    }
    return found;
}

QList<DriveSpace> DriveSpace::read(const QList<KnownVm> &vms)
{
    QList<DriveSpace> drives;
    for (const KnownVm &vm : vms) {
        if (!vm.config) {
            continue;
        }
        const QString &name = vm.config->name;
        for (const DiskConfig &disk : vm.config->disks) {
            // The space of a physical disk is not that of this computer.
            if (disk.physical) {
                continue;
            }
            const QStorageInfo storage(QFileInfo(VmStore::resolvePath(vm.folder, disk.file)).absolutePath());
            if (!storage.isValid() || !storage.isReady() || storage.bytesTotal() <= 0) {
                continue;
            }
            auto drive = std::ranges::find(drives, storage.rootPath(), &DriveSpace::root);
            if (drive == drives.end()) {
                drives.append({.root = storage.rootPath(), .freeBytes = storage.bytesAvailable(), .totalBytes = storage.bytesTotal(), .vms = {}});
                drive = std::prev(drives.end());
            }
            if (!drive->vms.contains(name)) {
                drive->vms.append(name);
            }
        }
    }
    return drives;
}

qint64 DriveSpace::limit(qint64 totalBytes)
{
    constexpr qint64 Most = 10LL * 1024 * 1024 * 1024;
    return std::min(totalBytes / 10, Most);
}

QList<Notification> DriveSpaceWatch::update(const QList<DriveSpace> &drives)
{
    QList<Notification> found;
    for (const DriveSpace &drive : drives) {
        const qint64 limit = DriveSpace::limit(drive.totalBytes);
        if (drive.freeBytes >= limit) {
            // A little more than the limit, so that a drive around it does not tell the same every minute.
            if (drive.freeBytes >= limit + limit / 10) {
                m_full.remove(drive.root);
            }
            continue;
        }
        if (m_full.contains(drive.root)) {
            continue;
        }
        m_full.insert(drive.root);
        const KFormat format;
        QStringList names = drive.vms;
        names.sort(Qt::CaseInsensitive);
        constexpr qsizetype Shown = 3;
        const qsizetype more = names.size() - Shown;
        QString list = names.mid(0, Shown).join(u", "_s);
        if (more > 0) {
            list = i18ncp("%2 is a list of names", "%2 and %1 more", "%2 and %1 more", more, list);
        }
        found.append({.kind = Notification::Kind::DriveFull,
                      .title = i18nc("@title", "Little space left for virtual machines"),
                      .text = i18n("The drive with the disk images of %1 has %2 left. When it is full, virtual machines pause.",
                                   list,
                                   format.formatByteSize(static_cast<double>(drive.freeBytes))),
                      .folder = {}});
    }
    return found;
}

} // namespace PlasmaVm
