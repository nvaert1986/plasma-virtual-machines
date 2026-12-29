// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "snapshot/autosnapshots.h"

#include "config/vmstore.h"
#include "lifecycle/userunits.h"
#include "lifecycle/vmcontrol.h"
#include "notify/desktopnotice.h"
#include "qemu/commandline.h"
#include "snapshot/snapshots.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStorageInfo>

#include <algorithm>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm::AutoSnapshots
{

namespace
{

bool hasTimer(const VmConfig &config)
{
    const SnapshotSchedule schedule = config.lifecycle.autoSnapshots.schedule;
    return !config.isTemplate && schedule != SnapshotSchedule::Off && schedule != SnapshotSchedule::Start;
}

QStringList writableImages(const QString &folder, const VmConfig &config)
{
    QStringList files;
    for (const DiskConfig &disk : config.disks) {
        if (!disk.physical && !disk.readOnly) {
            files.append(VmStore::resolvePath(folder, disk.file));
        }
    }
    return files;
}

/// Writing in a disk or changing the settings makes a file newer than the list of snapshots, which is touched at the end.
bool isUnchanged(const KnownVm &vm, const SnapshotIndex &index)
{
    if (index.current.isEmpty()) {
        return false;
    }
    QStringList files = writableImages(vm.folder, vm.validConfig());
    files.append(VmStore::configPath(vm.folder));
    if (vm.validConfig().uefi) {
        files.append(VmStore::resolvePath(vm.folder, vm.validConfig().uefi->variables));
    }
    const QDateTime made = QFileInfo(Snapshots::indexPath(vm.folder)).lastModified();
    return std::ranges::all_of(files, [&made](const QString &file) {
        return QFileInfo(file).lastModified() <= made;
    });
}

void touch(const QString &path)
{
    QFile file(path);
    if (file.open(QIODevice::ReadWrite)) {
        file.setFileTime(QDateTime::currentDateTimeUtc(), QFileDevice::FileModificationTime);
    }
}

Status checkRoom(const KnownVm &vm)
{
    QStringList places = writableImages(vm.folder, vm.validConfig());
    places.append(vm.folder);
    for (const QString &place : std::as_const(places)) {
        const QStorageInfo drive(QFileInfo(place).absolutePath());
        if (drive.isValid() && isTooFull(drive.bytesAvailable(), drive.bytesTotal())) {
            return fail(ErrorCode::WrongState, i18n("Less than 10% of the drive %1 is free, so no automatic snapshot was made.", drive.rootPath()));
        }
    }
    return {};
}

QString freeName(const SnapshotIndex &index)
{
    const QDateTime now = QDateTime::currentDateTime();
    QString name;
    for (const QString &format : {u"yyyy-MM-dd HH:mm"_s, u"yyyy-MM-dd HH:mm:ss"_s, u"yyyy-MM-dd HH:mm:ss.zzz"_s}) {
        name = i18nc("the name of a snapshot, %1 is a date and a time", "Automatic %1", now.toString(format));
        if (index.checkName(name)) {
            break;
        }
    }
    return name;
}

QString reason(SnapshotSchedule schedule)
{
    switch (schedule) {
    case SnapshotSchedule::Off:
        break;
    case SnapshotSchedule::Start:
        return i18n("Made before a start. It is deleted automatically when there are newer ones.");
    case SnapshotSchedule::Hour:
        return i18n("Made each hour. It is deleted automatically when there are newer ones.");
    case SnapshotSchedule::Day:
        return i18n("Made each day. It is deleted automatically when there are newer ones.");
    case SnapshotSchedule::Week:
        return i18n("Made each week. It is deleted automatically when there are newer ones.");
    }
    return {};
}

/// A problem is told once, until a snapshot succeeds or the user logs in again.
QString toldFile(const VmConfig &config)
{
    const Result<QString> base = Paths::runtimeBaseDir();
    return base ? QDir(*base).filePath(u"snapshot-told-"_s + Paths::uuidText(config.uuid)) : QString();
}

void tellOnce(const VmConfig &config, const Error &error)
{
    const QString told = toldFile(config);
    if (told.isEmpty() || QFileInfo::exists(told)) {
        return;
    }
    (void)QDir().mkpath(QFileInfo(told).absolutePath());
    QFile file(told);
    (void)file.open(QIODevice::WriteOnly);
    DesktopNotice::send(u"snapshotFailed"_s, i18nc("@title %1 is the name of a virtual machine", "Automatic snapshots of %1", config.name), error.message);
}

void makeAndTell(const KnownVm &vm)
{
    const Result<bool> made = make(vm);
    if (made) {
        QFile::remove(toldFile(vm.validConfig()));
        return;
    }
    // For the journal, when a timer does this.
    qWarning("%s: %s", qUtf8Printable(vm.validConfig().name), qUtf8Printable(made.error().fullText()));
    tellOnce(vm.validConfig(), made.error());
}

} // namespace

bool isDue(SnapshotSchedule schedule, const QDateTime &last, const QDateTime &now)
{
    if (schedule == SnapshotSchedule::Off || schedule == SnapshotSchedule::Start) {
        return false;
    }
    if (!last.isValid()) {
        return true;
    }
    const QDateTime before = last.toLocalTime();
    const QDateTime present = now.toLocalTime();
    if (schedule == SnapshotSchedule::Hour) {
        // In UTC, because an hour comes twice when the clock is put back.
        constexpr qint64 HourSec = 3600;
        return last.toSecsSinceEpoch() / HourSec != now.toSecsSinceEpoch() / HourSec;
    }
    if (schedule == SnapshotSchedule::Day) {
        return before.date() != present.date();
    }
    int yearBefore = 0;
    int yearNow = 0;
    const int weekBefore = before.date().weekNumber(&yearBefore);
    return weekBefore != present.date().weekNumber(&yearNow) || yearBefore != yearNow;
}

QStringList surplus(const SnapshotIndex &index, int keep)
{
    QStringList free;
    for (const Snapshot &snapshot : index.snapshots) {
        if (!snapshot.automatic) {
            continue;
        }
        qsizetype followers = 0;
        bool holdsOne = false;
        for (const Snapshot &other : index.snapshots) {
            if (other.parent == snapshot.id) {
                ++followers;
                holdsOne = holdsOne || !other.automatic;
            }
        }
        if (!holdsOne && followers <= 1) {
            free.append(snapshot.id);
        }
    }
    free.resize(std::max<qsizetype>(0, free.size() - std::max(keep, 1)));
    free.removeAll(index.current);
    return free;
}

bool isTooFull(qint64 freeBytes, qint64 totalBytes)
{
    return freeBytes < totalBytes / 10;
}

Result<bool> make(const KnownVm &vm)
{
    const VmConfig &config = vm.validConfig();
    const Result<SnapshotIndex> before = Snapshots::list(vm.folder);
    if (!before) {
        return fail(before.error());
    }
    const Result<VmState> state = VmControl::state(config);
    if (!state) {
        return fail(state.error());
    }
    if (*state == VmState::Stopped && isUnchanged(vm, *before)) {
        return false;
    }
    if (const Status room = checkRoom(vm); !room) {
        return fail(room.error());
    }
    const AutoSnapshotConfig &wanted = config.lifecycle.autoSnapshots;
    const Snapshots::Request request{.name = freeName(*before), .description = reason(wanted.schedule), .automatic = true};
    if (const Result<Snapshots::Outcome> taken = Snapshots::take(vm, request); !taken) {
        return fail(taken.error());
    }
    // The new one is there before an old one goes.
    const Result<SnapshotIndex> after = Snapshots::list(vm.folder);
    if (!after) {
        return fail(after.error());
    }
    const QStringList old = surplus(*after, wanted.keep);
    for (const QString &id : old) {
        if (const Result<Snapshots::Outcome> removed = Snapshots::remove(vm, id); !removed) {
            return fail(removed.error());
        }
    }
    touch(Snapshots::indexPath(vm.folder));
    return true;
}

void beforeStart(const KnownVm &vm)
{
    if (vm.validConfig().lifecycle.autoSnapshots.schedule == SnapshotSchedule::Start) {
        makeAndTell(vm);
    }
}

void runDue(const QList<KnownVm> &vms, const QDateTime &now)
{
    for (const KnownVm &vm : vms) {
        if (!vm.usable() || !hasTimer(vm.validConfig())) {
            continue;
        }
        const VmConfig &config = vm.validConfig();
        const Result<SnapshotIndex> index = Snapshots::list(vm.folder);
        QDateTime last;
        if (index) {
            for (const Snapshot &snapshot : index->snapshots) {
                last = snapshot.automatic ? snapshot.created : last;
            }
        }
        if (!isDue(config.lifecycle.autoSnapshots.schedule, last, now)) {
            continue;
        }
        const VmState state = VmControl::state(config).value_or(VmState::Stopped);
        // One that starts or stops, and an encrypted one that is off and that nobody can open now, have their turn later.
        const bool active = state == VmState::Running || state == VmState::Paused;
        if (!active && (state != VmState::Stopped || CommandLine::needsDiskKey(config))) {
            continue;
        }
        makeAndTell(vm);
    }
}

QString timerName()
{
    return Paths::unitPrefix() + u"snapshots.timer"_s;
}

QString serviceName()
{
    return Paths::unitPrefix() + u"snapshots.service"_s;
}

QString timerContent()
{
    // Each hour for all; the program sees which VM is due. Persistent: an hour in which this computer was off is made up for once.
    return u"[Unit]\n"
           "Description=Automatic snapshots of virtual machines\n"
           "\n"
           "[Timer]\n"
           "OnCalendar=hourly\n"
           "Persistent=true\n"
           "\n"
           "[Install]\n"
           "WantedBy=timers.target\n"_s;
}

QString serviceContent(const QString &cliBinary)
{
    return u"[Unit]\n"
           "Description=Automatic snapshots of virtual machines\n"
           "\n"
           "[Service]\n"
           "Type=oneshot\n"
           "Nice=10\n"
           "ExecStart=%1 internal snapshots-due\n"_s.arg(UserUnits::quoted(cliBinary));
}

Status fitTimer(const QList<KnownVm> &vms)
{
    const bool needed = std::ranges::any_of(vms, [](const KnownVm &vm) {
        return vm.usable() && hasTimer(vm.validConfig());
    });
    if (!needed && !std::ranges::all_of(vms, &KnownVm::usable)) {
        return {};
    }
    if (!needed) {
        const Status timer = UserUnits::remove(timerName());
        const Status service = UserUnits::remove(serviceName());
        return timer ? service : timer;
    }
    const QString cli = Paths::cliBinary();
    if (cli.isEmpty()) {
        return fail(ErrorCode::Preflight, i18n("The plasma-vm program was not found at its installed location."));
    }
    const auto isWritten = [](const QString &unit, const QString &content) {
        QFile file(UserUnits::filePath(unit));
        return file.open(QIODevice::ReadOnly) && file.readAll() == content.toUtf8();
    };
    const QString service = serviceContent(cli);
    if (isWritten(serviceName(), service) && isWritten(timerName(), timerContent())) {
        return {};
    }
    for (const auto &[unit, content] : {std::pair{serviceName(), service}, {timerName(), timerContent()}}) {
        if (const Status written = UserUnits::write(unit, content); !written) {
            return written;
        }
    }
    if (const Status reloaded = UserUnits::systemctl({u"daemon-reload"_s}); !reloaded) {
        return reloaded;
    }
    return UserUnits::systemctl({u"enable"_s, u"--now"_s, timerName()});
}

} // namespace PlasmaVm::AutoSnapshots
