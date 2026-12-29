// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "lifecycle/vmcontrol.h"
#include "manage/inventory.h"
#include "registry/groups.h"
#include "util/result.h"

#include <QFileSystemWatcher>
#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QThread>
#include <QTimer>
#include <QUuid>

#include <functional>
#include <memory>
#include <optional>

class QDBusMessage;

namespace PlasmaVm
{

class QmpSession;

/// One virtual machine with its state.
struct VmEntry {
    KnownVm vm;
    /// Absent for a VM that cannot be used, or whose state cannot be read.
    std::optional<VmStatus> status;
    /// Why the state cannot be read.
    std::optional<Error> statusError;

    [[nodiscard]] VmState state() const
    {
        return status ? status->state : VmState::Stopped;
    }
};

/// Everything known about all virtual machines at one moment.
struct VmSnapshot {
    QList<VmEntry> entries;
    QList<LocationProblem> problems;
    /// The registry itself cannot be read; the other members are empty then.
    std::optional<Error> registryError;
    /// Which VM is in which group of the list (USE-4).
    Groups groups = {};
    /// Files and folders whose change makes this outdated.
    QStringList watchPaths;
};

/// Follows all virtual machines without polling (WIN-1).
///
/// Changes come from three sources: systemd's signals about units, a watch on the registry,
/// the locations and the configuration files, and the events of running guests. Each only
/// says that something changed; what it became is then read again outside the calling thread.
class VmMonitor : public QObject
{
    Q_OBJECT

public:
    using Loader = std::function<VmSnapshot()>;

    /// @p loader replaces reading the real virtual machines, for tests. It runs in another
    /// thread.
    explicit VmMonitor(Loader loader = &VmMonitor::readAll, QObject *parent = nullptr);
    ~VmMonitor() override;

    /// Starts following. The first changed() comes when everything was read once.
    void start();

    /// Reads everything again soon. Several calls shortly after each other are combined.
    void refresh();

    [[nodiscard]] const VmSnapshot &snapshot() const
    {
        return m_snapshot;
    }
    /// True once everything was read for the first time.
    [[nodiscard]] bool isLoaded() const
    {
        return m_loaded;
    }

    /// The entry of the VM in @p folder, or null.
    [[nodiscard]] const VmEntry *find(const QString &folder) const;

    /// The connection to the session monitor of a VM that runs, or null. It exists until
    /// sessionClosing() was emitted for it.
    [[nodiscard]] QmpSession *session(const QUuid &uuid) const;

    /// Reads all VMs and their states. May take long.
    [[nodiscard]] static VmSnapshot readAll();

    /// What to tell when the watchdog of a guest did @p action, which is a word of QEMU.
    [[nodiscard]] static QString watchdogText(const QString &action);

Q_SIGNALS:
    void changed();
    void sessionClosing(const QUuid &uuid);
    /// The guest reported a crash, or its watchdog acted. The VM can go on all the same.
    void guestCrashed(const QUuid &uuid);

private:
    void load();
    void apply(VmSnapshot snapshot);
    void updateSessions();
    void updateWatches();

private Q_SLOTS:
    void onUnitSignal(const QDBusMessage &message);

private:
    Loader m_loader;
    VmSnapshot m_snapshot;
    /// The running or last loading thread.
    QPointer<QThread> m_thread;
    QTimer m_timer;
    QFileSystemWatcher m_watcher;
    QHash<QUuid, QmpSession *> m_sessions;
    /// What the watchdogs of the guests did since their last start, in words (ADV-8).
    QHash<QUuid, QString> m_watchdogs;
    bool m_loaded = false;
    bool m_loading = false;
    /// Something changed while it was being read.
    bool m_again = false;
};

} // namespace PlasmaVm
