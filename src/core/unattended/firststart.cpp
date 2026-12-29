// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "unattended/firststart.h"

#include "config/allocator.h"
#include "config/vmstore.h"
#include "host/hostuse.h"
#include "lifecycle/guestcontrol.h"
#include "lifecycle/launchplan.h"
#include "lifecycle/systemd.h"
#include "lifecycle/throwaway.h"
#include "qemu/commandline.h"
#include "registry/registry.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDateTime>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QThread>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <optional>

using namespace Qt::StringLiterals;

namespace PlasmaVm::FirstStart
{

namespace
{

constexpr qint64 MaxStateBytes = 4096;
constexpr int TimeoutMs = 10000;
/// In the runtime folder: when this run began.
constexpr QLatin1StringView BeganFileName("first-start-began");

QString statePath(const QString &vmFolder)
{
    return QDir(vmFolder).filePath(QString(StateFileName));
}

QString discPath(const QString &vmFolder)
{
    return QDir(vmFolder).filePath(QString(DiscFileName));
}

/// The drive of the disc, also when the disc is out already.
std::optional<QString> driveOf(const QString &vmFolder)
{
    static const QRegularExpression expression(u"^cd[0-9]{1,3}\\z"_s);
    const Result<QByteArray> data = readFileLimited(statePath(vmFolder), MaxStateBytes);
    const QString drive = data ? QJsonDocument::fromJson(*data).object().value("cdrom"_L1).toString() : QString();
    return expression.match(drive).hasMatch() ? std::optional(drive) : std::nullopt;
}

/// Removes the drive of a VM that is off, when nothing else is in it.
Status removeDrive(const QString &vmFolder)
{
    const std::optional<QString> id = driveOf(vmFolder);
    Result<VmConfig> config = VmStore::load(vmFolder);
    if (!id || !config) {
        return config ? Status() : fail(config.error());
    }
    const auto drive = std::ranges::find(config->cdroms, *id, &CdromConfig::id);
    if (drive != config->cdroms.end() && (drive->file.isEmpty() || drive->file == DiscFileName) && !drive->bootIndex) {
        config->cdroms.erase(drive);
        Allocator::dropUnusedController(*config);
        if (const Status saved = VmStore::save(vmFolder, *config); !saved) {
            return saved;
        }
    }
    return {};
}

} // namespace

Result<QByteArray> discFor(const VmConfig &config, const FirstStartData &data)
{
    // Another name each time, so that the guest does the work again.
    const QString instance = u"plasma-vm-"_s + Paths::uuidText(QUuid::createUuid());
    return CloudInit::disc(data, instance, config.nics.isEmpty() ? QString() : config.nics.constFirst().mac);
}

Status prepare(const QString &vmFolder, VmConfig &config, const FirstStartData &data)
{
    const Result<QByteArray> disc = discFor(config, data);
    return disc ? prepareDisc(vmFolder, config, *disc) : Status(fail(disc.error()));
}

Status prepareDisc(const QString &vmFolder, VmConfig &config, const QByteArray &disc)
{
    const std::optional<QString> present = driveOf(vmFolder);
    auto drive = std::ranges::find_if(config.cdroms, [&present](const CdromConfig &one) {
        return one.id == present && (one.file.isEmpty() || one.file == DiscFileName);
    });
    if (drive == config.cdroms.end()) {
        const Result<CdromConfig> added = Allocator::newCdrom(config);
        if (!added) {
            return fail(added.error());
        }
        config.cdroms.append(*added);
        drive = std::prev(config.cdroms.end());
    }
    drive->file = QString(DiscFileName);

    // Nobody else can open it, also not in the moment before it is filled.
    QSaveFile file(discPath(vmFolder));
    if (!file.open(QIODevice::WriteOnly) || !file.setPermissions(QFile::ReadOwner | QFile::WriteOwner) || file.write(disc) != disc.size() || !file.commit()) {
        return fail(ErrorCode::Io, i18n("Cannot create the file %1: %2", file.fileName(), file.errorString()));
    }
    return writeFileAtomic(statePath(vmFolder), QJsonDocument(QJsonObject{{u"formatVersion"_s, 1}, {u"cdrom"_s, drive->id}}).toJson());
}

bool isPending(const QString &vmFolder)
{
    return driveOf(vmFolder).has_value() && QFileInfo::exists(discPath(vmFolder));
}

Status checkTaken(const QString &vmFolder, const QString &vmName)
{
    if (!isPending(vmFolder)) {
        return {};
    }
    return fail(
        ErrorCode::WrongState,
        i18n("The disc for the first start is still in %1, with the hash of the password. Start the virtual machine once, or take the disc out.", vmName),
        {u"plasma-vm first-start %1 --cancel"_s.arg(vmName)});
}

Status takeOut(const KnownVm &vm)
{
    const std::optional<QString> id = driveOf(vm.folder);
    if (!id || !vm.config) {
        return fail(ErrorCode::WrongState, i18n("There is no disc for a first start in this virtual machine."));
    }
    const auto drive = std::ranges::find(vm.config->cdroms, *id, &CdromConfig::id);
    if (drive != vm.config->cdroms.end() && drive->file == DiscFileName) {
        if (const Status emptied = GuestControl::changeCd(vm, *id, {}, true); !emptied) {
            return emptied;
        }
    }
    if (!QFile::remove(discPath(vm.folder)) && QFileInfo::exists(discPath(vm.folder))) {
        return fail(ErrorCode::Io, i18n("Cannot remove %1, which has the hash of the password in it.", discPath(vm.folder)));
    }
    if (Systemd::state(Paths::unitName(vm.config->uuid)).value_or(UnitState::Active) != UnitState::Absent) {
        // The drive goes when the VM is off.
        return {};
    }
    if (const Status removed = removeDrive(vm.folder); !removed) {
        return removed;
    }
    removeFiles(vm.folder);
    return {};
}

void removeFiles(const QString &vmFolder)
{
    QFile::remove(discPath(vmFolder));
    QFile::remove(statePath(vmFolder));
}

Status startWatcher(const VmConfig &config, const QString &vmFolder)
{
    const Result<QString> runtimeDir = Paths::runtimeDir(config.uuid);
    // What a throwaway run does is forgotten, so that the disc is still needed after it.
    if (!runtimeDir || !isPending(vmFolder) || Throwaway::isActive(*runtimeDir)) {
        return {};
    }
    if (const Status written = writeFileAtomic(QDir(*runtimeDir).filePath(QString(BeganFileName)), QByteArray::number(QDateTime::currentSecsSinceEpoch()));
        !written) {
        return written;
    }
    UnitSpec unit;
    unit.name = Paths::cardUnitName(config.uuid, u"first-start"_s);
    unit.description = i18n("First start of %1", config.name);
    unit.execStart = {Paths::cliBinary(), u"internal"_s, u"first-start-watch"_s, Paths::uuidText(config.uuid)};
    unit.partOf = Paths::unitName(config.uuid);
    unit.slice = u"app-plasmavm.slice"_s;
    unit.timeoutStopSec = 10;
    unit.environment = HostUse::unitEnvironment();
    // For a test.
    for (const char *name : {"PLASMA_VM_UNIT_PREFIX", "PLASMA_VM_FIRST_START_SEC"}) {
        if (qEnvironmentVariableIsSet(name)) {
            unit.environment.append(QString::fromLatin1(name) + u'=' + qEnvironmentVariable(name));
        }
    }
    return Systemd::startTransient(unit, TimeoutMs);
}

int watch(const QUuid &uuid)
{
    const Result<QString> runtimeDir = Paths::runtimeDir(uuid);
    const Result<LaunchPlan> plan = runtimeDir ? LaunchPlan::load(*runtimeDir) : fail(runtimeDir.error());
    if (!plan) {
        (void)std::fputs(qPrintable(plan.error().fullText() + u'\n'), stderr);
        return 1;
    }
    const auto alive = [&] {
        return isPending(plan->vmFolder) && QFileInfo::exists(CommandLine::controlMonitorSocket(*runtimeDir));
    };
    // Shorter in a test.
    bool ok = false;
    const int given = qEnvironmentVariableIntValue("PLASMA_VM_FIRST_START_SEC", &ok);
    const QDeadlineTimer until(std::chrono::seconds(ok ? std::clamp(given, 1, TakeOutSec) : TakeOutSec));
    while (alive() && !until.hasExpired()) {
        QThread::msleep(static_cast<unsigned long>(std::clamp<qint64>(until.remainingTime(), 1, 5000)));
    }
    if (!alive()) {
        return 0;
    }
    const Result<VmConfig> config = VmStore::load(plan->vmFolder);
    const Status done = config && config->uuid == uuid ? takeOut(KnownVm{plan->vmFolder, *config, {}}) : Status(fail(ErrorCode::WrongState, plan->vmFolder));
    if (!done) {
        (void)std::fputs(qPrintable(done.error().fullText() + u'\n'), stderr);
    }
    return done ? 0 : 1;
}

void ended(const QString &vmFolder, const QString &runtimeDir)
{
    const Result<QByteArray> began = readFileLimited(QDir(runtimeDir).filePath(QString(BeganFileName)), 64);
    if (!began || !driveOf(vmFolder)) {
        return;
    }
    const qint64 seconds = QDateTime::currentSecsSinceEpoch() - began->toLongLong();
    if (isPending(vmFolder) && seconds < ReadSec) {
        // It can have ended before the guest looked.
        return;
    }
    if (removeDrive(vmFolder)) {
        removeFiles(vmFolder);
    }
}

} // namespace PlasmaVm::FirstStart
