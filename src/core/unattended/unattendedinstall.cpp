// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "unattended/unattendedinstall.h"

#include "config/allocator.h"
#include "config/hardware.h"
#include "config/vmstore.h"
#include "host/hostuse.h"
#include "lifecycle/guestcontrol.h"
#include "lifecycle/launchplan.h"
#include "lifecycle/systemd.h"
#include "qemu/commandline.h"
#include "qmp/qemuguestagent.h"
#include "qmp/qmpclient.h"
#include "registry/registry.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QThread>
#include <QTimeZone>

#include <linux/input-event-codes.h>

#include <algorithm>
#include <chrono>
#include <cstdio>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr qint64 MaxStateBytes = 16LL * 1024;
constexpr int TimeoutMs = 10000;

QString statePath(const QString &vmFolder)
{
    return QDir(vmFolder).filePath(QString(UnattendedInstall::StateFileName));
}

QString discPath(const QString &vmFolder)
{
    return QDir(vmFolder).filePath(QString(UnattendedInstall::DiscFileName));
}

/// The key for "Press any key to boot from CD". Not the space bar, which opens a menu in the boot manager of Windows.
Status pressKeys(const QString &runtimeDir, const QList<KeyPress> &keys)
{
    Result<QmpClient> client = QmpClient::connectLocked(CommandLine::controlMonitorSocket(runtimeDir), TimeoutMs);
    return client ? GuestControl::typeKeys(*client, keys, 50) : fail(client.error());
}

qint64 bytesSoFar(const QString &runtimeDir)
{
    Result<QmpClient> client = QmpClient::connectLocked(CommandLine::controlMonitorSocket(runtimeDir), TimeoutMs);
    const Result<QJsonValue> answer = client ? client->execute(u"query-blockstats"_s) : fail(client.error());
    return answer ? UnattendedInstall::usedBytes(answer->toArray()) : 0;
}

/// Whether the script of the answers came to its end.
bool saysReady(QemuGuestAgent &agent)
{
    const Result<QJsonValue> opened = agent.execute(u"guest-file-open"_s, {{u"path"_s, QString(AnswerFile::ReadyMark)}, {u"mode"_s, u"r"_s}});
    if (!opened) {
        return false;
    }
    (void)agent.execute(u"guest-file-close"_s, {{u"handle"_s, *opened}});
    return true;
}

/// Puts the disc with the answers in a drive of its own, and writes down what is going on. Gives the id of the drive.
Result<QString> addDisc(const QString &vmFolder, VmConfig &config, const QByteArray &disc, UnattendedState state)
{
    Result<CdromConfig> drive = Allocator::newCdrom(config);
    if (!drive) {
        return fail(drive.error());
    }
    // Nobody else can open it, also not in the moment before it is filled.
    QFile file(discPath(vmFolder));
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly, QFile::ReadOwner | QFile::WriteOwner) || file.write(disc) != disc.size() || !file.flush()) {
        return fail(ErrorCode::Io, i18n("Cannot create the file %1: %2", file.fileName(), file.errorString()));
    }
    drive->file = QString(UnattendedInstall::DiscFileName);
    config.cdroms.append(*drive);
    for (const CdromConfig &cdrom : std::as_const(config.cdroms)) {
        state.cdroms.append(cdrom.id);
    }
    if (const Status written = writeFileAtomic(statePath(vmFolder), state.toJson()); !written) {
        return fail(written.error());
    }
    return drive->id;
}

QString nameOf(UnattendedState::Kind kind)
{
    switch (kind) {
    case UnattendedState::Kind::Windows:
        break;
    case UnattendedState::Kind::Debian:
        return u"debian"_s;
    case UnattendedState::Kind::Fedora:
        return u"fedora"_s;
    }
    return u"windows"_s;
}

/// The keys that an installer wants at its start, until it reads a lot.
QList<KeyPress> keysFor(UnattendedState::Kind kind)
{
    switch (kind) {
    case UnattendedState::Kind::Windows:
        break;
    case UnattendedState::Kind::Debian:
        return {};
    case UnattendedState::Kind::Fedora:
        // The second line of the menu, which is the default, first reads the whole disc to test it.
        return {KeyPress{.key = KEY_UP}, KeyPress{.key = KEY_ENTER}};
    }
    return {KeyPress{.key = KEY_ENTER}};
}

/// Whether the installed system runs.
bool isReady(QemuGuestAgent &agent, UnattendedState::Kind kind)
{
    if (kind == UnattendedState::Kind::Windows) {
        return saysReady(agent);
    }
    const Result<QJsonValue> fileSystems = agent.execute(u"guest-get-fsinfo"_s);
    return fileSystems && UnattendedInstall::isInstalledLinux(fileSystems->toArray());
}

} // namespace

QByteArray UnattendedState::toJson() const
{
    return QJsonDocument(QJsonObject{
                             {u"formatVersion"_s, 1},
                             {u"system"_s, system},
                             {u"kind"_s, nameOf(kind)},
                             {u"reportsReady"_s, reportsReady},
                             {u"cdroms"_s, QJsonArray::fromStringList(cdroms)},
                             {u"isReady"_s, isReady},
                         })
        .toJson();
}

Result<UnattendedState> UnattendedState::fromJson(const QByteArray &data)
{
    const QJsonObject object = QJsonDocument::fromJson(data).object();
    UnattendedState state;
    // It can come from a folder of somebody else, and it is shown.
    state.system = object.value("system"_L1).toString().left(100);
    state.system.removeIf([](QChar character) {
        return !character.isPrint();
    });
    for (const UnattendedState::Kind kind : {Kind::Debian, Kind::Fedora}) {
        if (object.value("kind"_L1).toString() == nameOf(kind)) {
            state.kind = kind;
        }
    }
    state.reportsReady = object.value("reportsReady"_L1).toBool();
    state.isReady = object.value("isReady"_L1).toBool();
    static const QRegularExpression idExpression(u"^cd[0-9]{1,3}\\z"_s);
    const QJsonArray cdroms = object.value("cdroms"_L1).toArray();
    for (const auto &cdrom : cdroms) {
        if (idExpression.match(cdrom.toString()).hasMatch() && state.cdroms.size() < Limits::MaxCdroms) {
            state.cdroms.append(cdrom.toString());
        }
    }
    if (object.value("formatVersion"_L1).toInt() != 1 || state.system.isEmpty() || state.cdroms.isEmpty()) {
        return fail(ErrorCode::InvalidConfig, i18n("The file about the installation is damaged."));
    }
    return state;
}

std::optional<UnattendedState> UnattendedState::load(const QString &vmFolder)
{
    const Result<QByteArray> data = readFileLimited(statePath(vmFolder), MaxStateBytes);
    const Result<UnattendedState> state = data ? fromJson(*data) : fail(data.error());
    return state ? std::optional(*state) : std::nullopt;
}

namespace UnattendedInstall
{

Status checkHardware(DiskBus disk, bool driversCd)
{
    // Windows 10 and later have a driver for these.
    const bool known = disk == DiskBus::Sata || disk == DiskBus::Ide || disk == DiskBus::Nvme || disk == DiskBus::LsiSas || disk == DiskBus::MegaSas;
    const bool isVirtio = disk == DiskBus::VirtioBlk || disk == DiskBus::VirtioScsi;
    if (known || (isVirtio && driversCd)) {
        return {};
    }
    return fail(ErrorCode::Usage,
                isVirtio
                    ? i18n("Without the CD with VirtIO drivers Microsoft Windows cannot install itself on this disk connection. Add that CD, or choose SATA.")
                    : i18n("Microsoft Windows cannot install itself on the disk connection %1. Choose SATA, or VirtIO with the CD with drivers.",
                           Hardware::label(disk)));
}

Status prepare(const QString &vmFolder, VmConfig &config, const WindowsAnswers &answers, bool driversCd)
{
    if (config.disks.size() != 1 || config.cdroms.isEmpty()) {
        return fail(ErrorCode::Usage, i18n("Only a new virtual machine with one empty disk and a CD can install itself."));
    }
    // Local time is that of this computer, so in another time zone the clock of Windows would be wrong after every start.
    if (answers.timeZone != WindowsRegional::timeZoneFor(QTimeZone::systemTimeZoneId())) {
        config.machine.clock = ClockBase::Utc;
    }
    const AnswerFile::Machine machine{
        .uefi = config.uefi.has_value(),
        .disk = config.disks.constFirst().bus,
        .nic = config.nics.isEmpty() ? NicModel::E1000e : config.nics.constFirst().model,
        .driversCd = driversCd,
        .utcClock = config.machine.clock == ClockBase::Utc,
    };
    if (const Status possible = checkHardware(machine.disk, driversCd); !possible) {
        return possible;
    }
    const Result<QByteArray> disc = AnswerFile::disc(answers, machine);
    if (!disc) {
        return fail(disc.error());
    }
    UnattendedState state;
    state.system = answers.edition.displayName.isEmpty() ? answers.edition.name : answers.edition.displayName;
    state.reportsReady = driversCd && config.agents.qemu;
    const Result<QString> drive = addDisc(vmFolder, config, *disc, state);
    return drive ? Status() : fail(drive.error());
}

Status prepare(const QString &vmFolder, VmConfig &config, const LinuxAnswers &answers, QStringList &bootOrder)
{
    if (config.disks.size() != 1 || config.cdroms.isEmpty()) {
        return fail(ErrorCode::Usage, i18n("Only a new virtual machine with one empty disk and a CD can install itself."));
    }
    const bool isDebian = answers.medium.family == LinuxMedium::Family::Debian;
    if (isDebian && !config.uefi) {
        return fail(ErrorCode::Usage, i18n("Debian can only install itself in a virtual machine with UEFI. Choose that as the firmware."));
    }
    const Result<QByteArray> disc = LinuxInstall::disc(answers);
    if (!disc) {
        return fail(disc.error());
    }
    UnattendedState state;
    state.kind = isDebian ? UnattendedState::Kind::Debian : UnattendedState::Kind::Fedora;
    state.system = answers.medium.name;
    state.reportsReady = config.agents.qemu;
    const Result<QString> drive = addDisc(vmFolder, config, *disc, state);
    if (!drive) {
        return fail(drive.error());
    }
    if (isDebian) {
        const qsizetype iso = bootOrder.indexOf(config.cdroms.constFirst().id);
        bootOrder.insert(iso < 0 ? bootOrder.size() : iso, *drive);
    }
    return {};
}

bool isInstalling(const QString &vmFolder)
{
    const std::optional<UnattendedState> state = UnattendedState::load(vmFolder);
    return state && !state->isReady;
}

Status checkReady(const QString &vmFolder, const QString &vmName)
{
    if (!isInstalling(vmFolder)) {
        return {};
    }
    return fail(ErrorCode::WrongState,
                i18n("A system is still installing itself in %1. Wait until that is ready, because until then the password of the account is in the folder of "
                     "the virtual machine.",
                     vmName));
}

Status finish(const KnownVm &vm)
{
    std::optional<UnattendedState> state = UnattendedState::load(vm.folder);
    if (!state || state->isReady || !vm.config) {
        return fail(ErrorCode::WrongState, i18n("No installation is busy in this virtual machine."));
    }
    KnownVm now = vm;
    for (const QString &id : std::as_const(state->cdroms)) {
        const auto drive = std::ranges::find(now.config->cdroms, id, &CdromConfig::id);
        if (drive == now.config->cdroms.end() || drive->file.isEmpty()) {
            continue;
        }
        // Windows has no reason any more to hold on to it.
        if (const Status emptied = GuestControl::changeCd(now, id, {}, true); !emptied) {
            return emptied;
        }
        const Result<VmConfig> saved = VmStore::load(vm.folder);
        if (!saved) {
            return fail(saved.error());
        }
        now.config = *saved;
    }
    if (!QFile::remove(discPath(vm.folder)) && QFileInfo::exists(discPath(vm.folder))) {
        return fail(ErrorCode::Io, i18n("Cannot remove %1, which has the password of the account in it.", discPath(vm.folder)));
    }
    state->isReady = true;
    if (const Status written = writeFileAtomic(statePath(vm.folder), state->toJson()); !written) {
        return written;
    }
    if (Systemd::state(Paths::unitName(now.config->uuid)).value_or(UnitState::Active) == UnitState::Absent) {
        tidy(vm.folder);
    }
    return {};
}

void tidy(const QString &vmFolder)
{
    const std::optional<UnattendedState> state = UnattendedState::load(vmFolder);
    if (!state || !state->isReady) {
        return;
    }
    Result<VmConfig> config = VmStore::load(vmFolder);
    if (!config) {
        return;
    }
    const auto drive = std::ranges::find(config->cdroms, state->cdroms.constLast(), &CdromConfig::id);
    // The user can have put another CD in it.
    if (drive != config->cdroms.end() && drive->file.isEmpty() && (!drive->bootIndex || state->kind == UnattendedState::Kind::Debian)) {
        QStringList order = Allocator::bootOrder(*config);
        const bool wasInOrder = order.removeOne(drive->id);
        config->cdroms.erase(drive);
        if (wasInOrder && !Allocator::setBootOrder(*config, order)) {
            return;
        }
        if (!VmStore::save(vmFolder, *config)) {
            // Another time. An empty drive does no harm.
            return;
        }
    }
    QFile::remove(statePath(vmFolder));
}

void removeFiles(const QString &vmFolder)
{
    QFile::remove(discPath(vmFolder));
    QFile::remove(statePath(vmFolder));
}

Status startWatcher(const VmConfig &config, const QString &vmFolder)
{
    if (!isInstalling(vmFolder)) {
        return {};
    }
    UnitSpec unit;
    unit.name = Paths::cardUnitName(config.uuid, u"install"_s);
    unit.description = i18n("Installation in %1", config.name);
    unit.execStart = {Paths::cliBinary(), u"internal"_s, u"install-watch"_s, Paths::uuidText(config.uuid)};
    unit.partOf = Paths::unitName(config.uuid);
    unit.slice = u"app-plasmavm.slice"_s;
    unit.environment = HostUse::unitEnvironment();
    unit.timeoutStopSec = 10;
    return Systemd::startTransient(unit, TimeoutMs);
}

qint64 usedBytes(const QJsonArray &blockStatistics)
{
    double bytes = 0;
    for (const auto &device : blockStatistics) {
        const QJsonObject statistics = device.toObject().value("stats"_L1).toObject();
        bytes += statistics.value("rd_bytes"_L1).toDouble() + statistics.value("wr_bytes"_L1).toDouble();
    }
    // Far more than any limit, and never outside the range of the number.
    return static_cast<qint64>(std::clamp(bytes, 0.0, 1e15));
}

bool isInstalledLinux(const QJsonArray &fileSystems)
{
    return std::ranges::any_of(fileSystems, [](const auto &fileSystem) {
        const QString place = fileSystem.toObject().value("mountpoint"_L1).toString();
        // The installer has them too, but below another folder.
        return place == "/boot"_L1 || place == "/boot/efi"_L1;
    });
}

int watch(const QUuid &uuid)
{
    const auto say = [](const Error &error) {
        (void)std::fputs(qPrintable(error.fullText() + u'\n'), stderr);
        return 1;
    };
    const Result<QString> runtimeDir = Paths::runtimeDir(uuid);
    const Result<LaunchPlan> plan = runtimeDir ? LaunchPlan::load(*runtimeDir) : fail(runtimeDir.error());
    if (!plan) {
        return say(plan.error());
    }
    const auto alive = [&] {
        return isInstalling(plan->vmFolder) && QFileInfo::exists(CommandLine::controlMonitorSocket(*runtimeDir));
    };

    // The question for a key stands there for five seconds, some time after the start. A key that nobody asked for does nothing.
    constexpr int KeyEveryMs = 1000;
    const std::optional<UnattendedState> state = UnattendedState::load(plan->vmFolder);
    if (!state) {
        return 0;
    }
    const QList<KeyPress> keys = keysFor(state->kind);
    const QDeadlineTimer longest(std::chrono::minutes(5));
    while (!keys.isEmpty() && alive() && !longest.hasExpired() && bytesSoFar(*runtimeDir) < StartedBytes) {
        (void)pressKeys(*runtimeDir, keys);
        QThread::msleep(KeyEveryMs);
    }
    if (!state->reportsReady) {
        return 0;
    }
    constexpr int AskEveryMs = 5000;
    // An agent that may not open files says nothing about the script, so after a while its answer is enough.
    constexpr auto LongEnough = std::chrono::minutes(15);
    std::optional<QDeadlineTimer> answeringUntil;
    while (alive()) {
        QThread::msleep(AskEveryMs);
        Result<QemuGuestAgent> agent = QemuGuestAgent::connectTo(CommandLine::guestAgentSocket(*runtimeDir));
        if (!agent) {
            answeringUntil.reset();
            continue;
        }
        if (!answeringUntil) {
            answeringUntil.emplace(LongEnough);
        }
        if (!isReady(*agent, state->kind) && (state->kind != UnattendedState::Kind::Windows || !answeringUntil->hasExpired())) {
            continue;
        }
        const Result<VmConfig> config = VmStore::load(plan->vmFolder);
        const Status finished =
            config && config->uuid == uuid ? finish(KnownVm{plan->vmFolder, *config, {}}) : Status(fail(ErrorCode::WrongState, plan->vmFolder));
        if (finished) {
            return 0;
        }
        (void)say(finished.error());
    }
    return 0;
}

} // namespace UnattendedInstall

} // namespace PlasmaVm
