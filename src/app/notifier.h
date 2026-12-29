// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "notify/notifications.h"

#include <QObject>
#include <QTimer>

#include <functional>

namespace PlasmaVm
{

/// Shows notifications on the desktop while the application runs, also in the tray (NOTE-6).
class Notifier : public QObject
{
    Q_OBJECT

public:
    using Show = std::function<void(const Notification &)>;

    /// @p show replaces the desktop, for tests (TST-42).
    explicit Notifier(VmMonitor *monitor, Show show = {}, QObject *parent = nullptr);

    void tell(const Notification &notification);

    /// The name in the `.notifyrc` file, where the user can switch each kind off (NOTE-4).
    [[nodiscard]] static QString eventId(Notification::Kind kind);

Q_SIGNALS:
    /// The user clicked on a notification about this VM (NOTE-5).
    void openRequested(const QString &folder);

private:
    void onSnapshot();
    void onGuestCrashed(const QUuid &uuid);
    void readDrives();
    void showOnDesktop(const Notification &notification);

    VmMonitor *m_monitor;
    Show m_show;
    VmSnapshot m_last;
    /// The first snapshot tells nothing: what happened before is in the list already.
    bool m_known = false;
    DriveSpaceWatch m_drives;
    QTimer m_driveTimer;
    bool m_readingDrives = false;
};

} // namespace PlasmaVm
