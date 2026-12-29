// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "notifier.h"

#include "util/background.h"

#include <KLocalizedString>
#include <KNotification>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr int DriveIntervalMs = 60 * 1000;

} // namespace

Notifier::Notifier(VmMonitor *monitor, Show show, QObject *parent)
    : QObject(parent)
    , m_monitor(monitor)
    , m_show(std::move(show))
{
    if (!m_show) {
        m_show = [this](const Notification &notification) {
            showOnDesktop(notification);
        };
    }
    connect(m_monitor, &VmMonitor::changed, this, &Notifier::onSnapshot);
    connect(m_monitor, &VmMonitor::guestCrashed, this, &Notifier::onGuestCrashed);
    connect(&m_driveTimer, &QTimer::timeout, this, &Notifier::readDrives);
    m_driveTimer.start(DriveIntervalMs);
}

QString Notifier::eventId(Notification::Kind kind)
{
    switch (kind) {
    case Notification::Kind::VmFailed:
        return u"vmFailed"_s;
    case Notification::Kind::GuestCrashed:
        return u"guestCrashed"_s;
    case Notification::Kind::DiskError:
        return u"diskError"_s;
    case Notification::Kind::DriveFull:
        return u"driveFull"_s;
    case Notification::Kind::Installed:
        return u"installed"_s;
    case Notification::Kind::TaskDone:
        return u"taskDone"_s;
    case Notification::Kind::TaskFailed:
        return u"taskFailed"_s;
    }
    return {};
}

void Notifier::tell(const Notification &notification)
{
    m_show(notification);
}

void Notifier::onSnapshot()
{
    const bool first = !std::exchange(m_known, true);
    if (!first) {
        const QList<Notification> found = NotificationRules::compare(m_last, m_monitor->snapshot());
        for (const Notification &notification : found) {
            tell(notification);
        }
    }
    m_last = m_monitor->snapshot();
    if (first) {
        readDrives();
    }
}

void Notifier::onGuestCrashed(const QUuid &uuid)
{
    const QList<VmEntry> &entries = m_monitor->snapshot().entries;
    const auto entry = std::ranges::find_if(entries, [&uuid](const VmEntry &other) {
        return other.vm.config && other.vm.config->uuid == uuid;
    });
    if (entry != entries.cend() && entry->vm.config) {
        tell({.kind = Notification::Kind::GuestCrashed,
              .title = i18nc("@title %1 is the name of a virtual machine", "The system in %1 crashed", entry->vm.config->name),
              .text = i18n("The guest reported it, or did not answer its watchdog any more."),
              .folder = entry->vm.folder});
    }
}

void Notifier::readDrives()
{
    // A drive in the network can take minutes to answer, and then the next look has to wait.
    if (m_readingDrives || !m_known) {
        return;
    }
    m_readingDrives = true;
    QList<KnownVm> vms;
    for (const VmEntry &entry : m_monitor->snapshot().entries) {
        vms.append(entry.vm);
    }
    runInBackground(
        this,
        [vms] {
            return DriveSpace::read(vms);
        },
        [this](const QList<DriveSpace> &drives) {
            m_readingDrives = false;
            const QList<Notification> found = m_drives.update(drives);
            for (const Notification &notification : found) {
                tell(notification);
            }
        });
}

void Notifier::showOnDesktop(const Notification &notification)
{
    const bool lasting = notification.kind != Notification::Kind::TaskDone;
    // It deletes itself when it is closed.
    auto *shown = new KNotification(eventId(notification.kind), lasting ? KNotification::Persistent : KNotification::CloseOnTimeout);
    shown->setComponentName(u"plasma-virtual-machines"_s);
    // The text is read as HTML, and names of files can have anything in them.
    shown->setTitle(notification.title);
    shown->setText(notification.text.toHtmlEscaped());
    KNotificationAction *open = shown->addDefaultAction(i18nc("@action:button", "Open"));
    connect(open, &KNotificationAction::activated, this, [this, folder = notification.folder] {
        Q_EMIT openRequested(folder);
    });
    shown->sendEvent();
}

} // namespace PlasmaVm
