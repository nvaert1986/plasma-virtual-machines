// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config/vmstore.h"
#include "notifier.h"
#include "notify/notifications.h"
#include "testsupport.h"

#include <KConfig>

#include <QDir>
#include <QFileInfo>
#include <QSignalSpy>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;

namespace
{

constexpr qint64 GiB = 1024LL * 1024 * 1024;

LastExit lastExit(int minute, LastExit::Reason reason, const QString &result)
{
    return {.time = QDateTime({2026, 1, 1}, {12, minute}, QTimeZone::UTC), .reason = reason, .serviceResult = result, .exitCode = {}, .exitStatus = {}};
}

VmEntry invented(const QString &name, VmState state, const std::optional<LastExit> &end = {}, const QString &guestStatus = {})
{
    VmEntry entry;
    entry.vm.folder = u"/nonexistent/"_s + name;
    VmConfig config = TestSupport::sampleConfig();
    config.name = name;
    entry.vm.config = config;
    entry.status = VmStatus{.state = state, .guestStatus = guestStatus, .lastExit = end, .pendingChanges = false, .warnings = {}};
    return entry;
}

QList<Notification::Kind> kinds(const QList<Notification> &notifications)
{
    QList<Notification::Kind> list;
    for (const Notification &notification : notifications) {
        list.append(notification.kind);
    }
    return list;
}

QList<Notification::Kind> between(const VmEntry &before, const VmEntry &after)
{
    return kinds(NotificationRules::compare(VmSnapshot{.entries = {before}, .problems = {}, .registryError = {}, .groups = {}, .watchPaths = {}},
                                            VmSnapshot{.entries = {after}, .problems = {}, .registryError = {}, .groups = {}, .watchPaths = {}}));
}

} // namespace

class NotifyTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    /// NOTE-1.
    void tellsOnlyWhatNobodyAskedFor()
    {
        using enum LastExit::Reason;
        using Kind = Notification::Kind;
        const LastExit old = lastExit(1, Unrequested, u"exit-code"_s);
        const VmEntry running = invented(u"a"_s, VmState::Running, old);
        const auto stopped = [](const LastExit &end) {
            return invented(u"a"_s, VmState::Stopped, end);
        };
        QCOMPARE(between(running, stopped(lastExit(2, Unrequested, u"core-dump"_s))), QList<Kind>{Kind::VmFailed});
        // Its guest shut down, the user asked for it, it took too long, or it was forced.
        QCOMPARE(between(running, stopped(lastExit(2, Unrequested, u"success"_s))), QList<Kind>{});
        QCOMPARE(between(running, stopped(lastExit(2, Requested, u"success"_s))), QList<Kind>{});
        QCOMPARE(between(running, stopped(lastExit(2, Timeout, u"exit-code"_s))), QList<Kind>{});
        QCOMPARE(between(running, stopped(lastExit(2, Forced, u"signal"_s))), QList<Kind>{});
        // UNA-10: also when the VM went off right after it.
        VmEntry installing = running;
        installing.status->installation = UnattendedState{.system = u"Windows 11 Pro"_s, .reportsReady = true, .cdroms = {u"cd0"_s}, .isReady = false};
        VmEntry installed = installing;
        installed.status->installation->isReady = true;
        QCOMPARE(between(installing, installed), QList<Kind>{Kind::Installed});
        QCOMPARE(between(installing, running), QList<Kind>{Kind::Installed});
        QCOMPARE(between(installing, installing), QList<Kind>{});
        QCOMPARE(between(installed, running), QList<Kind>{});
        // The end of an earlier run, while that of this one is not written yet.
        QCOMPARE(between(running, stopped(old)), QList<Kind>{});
        // A start that fails is told by the one who started it.
        QCOMPARE(between(invented(u"a"_s, VmState::Starting, old), stopped(lastExit(2, Unrequested, u"exit-code"_s))), QList<Kind>{});
        QCOMPARE(between(stopped(old), stopped(lastExit(2, Unrequested, u"exit-code"_s))), QList<Kind>{});

        const VmEntry full = invented(u"a"_s, VmState::Paused, old, u"io-error"_s);
        QCOMPARE(between(running, full), QList<Kind>{Kind::DiskError});
        QCOMPARE(between(full, full), QList<Kind>{});
        QCOMPARE(between(running, invented(u"a"_s, VmState::Paused, old, u"internal-error"_s)), QList<Kind>{Kind::VmFailed});
        QCOMPARE(between(running, invented(u"a"_s, VmState::Paused, old)), QList<Kind>{});
        // One that was not there before.
        QCOMPARE(between(invented(u"b"_s, VmState::Running), full), QList<Kind>{});
    }

    /// NOTE-2.
    void tellsOnceThatADriveIsFull()
    {
        QCOMPARE(DriveSpace::limit(500 * GiB), 10 * GiB);
        QCOMPARE(DriveSpace::limit(50 * GiB), 5 * GiB);
        const auto drive = [](qint64 freeBytes) {
            return QList<DriveSpace>{{.root = u"/secret/place"_s, .freeBytes = freeBytes, .totalBytes = 500 * GiB, .vms = {u"b"_s, u"a"_s, u"d"_s, u"c"_s}}};
        };
        DriveSpaceWatch watch;
        QVERIFY(watch.update(drive(10 * GiB)).isEmpty());
        const QList<Notification> told = watch.update(drive(10 * GiB - 1));
        QCOMPARE(kinds(told), QList<Notification::Kind>{Notification::Kind::DriveFull});
        QVERIFY2(told.first().text.contains(u"a, b, c and 1 more"_s), qPrintable(told.first().text));
        // It can be on a locked screen (NOTE-5).
        QVERIFY(!told.first().text.contains(u"secret"_s) && !told.first().title.contains(u"secret"_s));
        QVERIFY(watch.update(drive(5 * GiB)).isEmpty());
        QVERIFY(watch.update(drive(10 * GiB + 1)).isEmpty());
        QVERIFY(watch.update(drive(9 * GiB)).isEmpty());
        QVERIFY(watch.update(drive(11 * GiB)).isEmpty());
        QCOMPARE(watch.update(drive(9 * GiB)).size(), 1);
        QVERIFY(watch.update({}).isEmpty());
    }

    void readsDrives()
    {
        const QTemporaryDir folder;
        KnownVm vm;
        vm.folder = folder.path();
        vm.config = TestSupport::sampleConfig();
        QVERIFY(!vm.config->disks.isEmpty());
        QVERIFY(QDir().mkpath(QFileInfo(VmStore::resolvePath(vm.folder, vm.config->disks.first().file)).path()));
        KnownVm unreadable;
        const QList<DriveSpace> drives = DriveSpace::read({vm, vm, unreadable});
        QCOMPARE(drives.size(), 1);
        QCOMPARE(drives.first().root, QStorageInfo(folder.path()).rootPath());
        QCOMPARE(drives.first().vms, QStringList{vm.config->name});
        QVERIFY(drives.first().totalBytes > 0 && drives.first().freeBytes >= 0);
    }

    void followsTheMonitor()
    {
        std::atomic_int step = 0;
        VmMonitor monitor([&step] {
            const LastExit old = lastExit(1, LastExit::Reason::Unrequested, u"exit-code"_s);
            const LastExit end = lastExit(2, LastExit::Reason::Unrequested, u"core-dump"_s);
            // What it finds at the start is no news, however bad.
            return VmSnapshot{.entries = {step == 0 ? invented(u"a"_s, VmState::Running, old) : invented(u"a"_s, VmState::Stopped, end)},
                              .problems = {},
                              .registryError = {},
                              .groups = {},
                              .watchPaths = {}};
        });
        QList<Notification> shown;
        const Notifier notifier(&monitor, [&shown](const Notification &notification) {
            shown.append(notification);
        });
        QSignalSpy changed(&monitor, &VmMonitor::changed);
        monitor.start();
        QTRY_COMPARE(changed.size(), 1);
        QVERIFY(shown.isEmpty());
        const QUuid uuid = monitor.snapshot().entries.first().vm.config->uuid;
        Q_EMIT monitor.guestCrashed(uuid);
        Q_EMIT monitor.guestCrashed(QUuid::createUuid());
        QCOMPARE(kinds(shown), QList<Notification::Kind>{Notification::Kind::GuestCrashed});
        step = 1;
        monitor.refresh();
        QTRY_COMPARE(shown.size(), 2);
        QCOMPARE(shown.last().kind, Notification::Kind::VmFailed);
        QCOMPARE(shown.last().folder, u"/nonexistent/a"_s);
    }

    /// NOTE-4: each kind has its place in the settings of Plasma.
    void everyKindIsInTheSettings()
    {
        const KConfig file(QStringLiteral(PVM_NOTIFYRC), KConfig::SimpleConfig);
        for (int kind = 0; kind <= static_cast<int>(Notification::Kind::TaskFailed); ++kind) {
            const QString id = Notifier::eventId(static_cast<Notification::Kind>(kind));
            QVERIFY(!id.isEmpty());
            QVERIFY2(file.hasGroup(QString(u"Event/"_s + id)), qPrintable(id));
        }
        QVERIFY(Notifier::eventId(static_cast<Notification::Kind>(static_cast<int>(Notification::Kind::TaskFailed) + 1)).isEmpty());
    }
};

QTEST_GUILESS_MAIN(NotifyTest)
#include "notifytest.moc"
