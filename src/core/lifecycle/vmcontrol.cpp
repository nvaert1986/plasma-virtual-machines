// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/vmcontrol.h"

#include "browse/browsing.h"
#include "config/hardware.h"
#include "config/vmstore.h"
#include "firmware/uefiimages.h"
#include "host/diskaccess.h"
#include "host/hostcards.h"
#include "host/hostcheck.h"
#include "host/hostuse.h"
#include "host/processor.h"
#include "lifecycle/launchplan.h"
#include "lifecycle/memoryblocks.h"
#include "lifecycle/runningconfig.h"
#include "lifecycle/sleepguard.h"
#include "lifecycle/systemd.h"
#include "lifecycle/throwaway.h"
#include "lifecycle/usbcontrol.h"
#include "manage/encrypteddisks.h"
#include "osinfo/oslist.h"
#include "qemu/commandline.h"
#include "qmp/qmpclient.h"
#include "registry/localaccess.h"
#include "snapshot/autosnapshots.h"
#include "snapshot/snapshots.h"
#include "storage/diskkey.h"
#include "unattended/firststart.h"
#include "unattended/unattendedinstall.h"
#include "util/fileio.h"
#include "util/paths.h"
#include "util/secretfile.h"

#include <KLocalizedString>

#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QScopeGuard>
#include <QSet>
#include <QThread>
#include <QTimeZone>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr int StartTimeoutMs = 60000;
constexpr int UnitJobTimeoutMs = 30000;
constexpr int StopMarginSec = 15;

// Marker files in the runtime directory. They carry no content; their presence tells the
// cleanup command how the run ended.
constexpr QLatin1StringView StopRequestedMarker("stop-requested");
constexpr QLatin1StringView StopTimeoutMarker("stop-timeout");
constexpr QLatin1StringView StopForcedMarker("stop-forced");
// Present while the state of a paused guest is loaded but the guest has never run.
constexpr QLatin1StringView LoadedPausedMarker("loaded-paused");

void touch(const QString &runtimeDir, QLatin1StringView marker)
{
    QFile file(QDir(runtimeDir).filePath(QString(marker)));
    if (file.open(QIODevice::WriteOnly)) {
        file.close();
    }
}

bool exists(const QString &runtimeDir, QLatin1StringView marker)
{
    return QFileInfo::exists(QDir(runtimeDir).filePath(QString(marker)));
}

void logLine(const QString &text)
{
    // Inside the unit, standard error goes to the journal.
    const QByteArray line = text.toLocal8Bit() + '\n';
    (void)std::fputs(line.constData(), stderr);
}

/// Opens the control monitor of a running VM.
Result<QmpClient> openControl(const QString &runtimeDir, int timeoutMs)
{
    return QmpClient::connectLocked(CommandLine::controlMonitorSocket(runtimeDir), timeoutMs);
}

struct GuestStatus {
    bool running = false;
    QString status;
};

Result<GuestStatus> queryGuest(QmpClient &client)
{
    const Result<QJsonValue> reply = client.execute(u"query-status"_s, {}, 5000);
    if (!reply) {
        return fail(reply.error());
    }
    const QJsonObject object = reply->toObject();
    GuestStatus guest;
    guest.running = object.value("running"_L1).toBool();
    guest.status = object.value("status"_L1).toString();
    return guest;
}

/// Runs one command on the control monitor of a VM that must be running.
Status controlCommand(const KnownVm &vm, const QString &command, const QJsonObject &arguments = {})
{
    if (!vm.config) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration of this virtual machine cannot be read."));
    }
    const Result<VmState> current = VmControl::state(*vm.config);
    if (!current) {
        return fail(current.error());
    }
    if (*current != VmState::Running && *current != VmState::Paused) {
        return fail(ErrorCode::WrongState, i18n("The virtual machine %1 is not running.", vm.config->name));
    }
    const Result<QString> runtimeDir = Paths::runtimeDir(vm.config->uuid);
    if (!runtimeDir) {
        return fail(runtimeDir.error());
    }
    Result<QmpClient> client = openControl(*runtimeDir, 10000);
    if (!client) {
        return fail(client.error());
    }
    const Result<QJsonValue> reply = client->execute(command, arguments);
    if (!reply) {
        return fail(reply.error());
    }
    return {};
}

/// How long the guest agent has for a shutdown before the power button is pressed as well.
constexpr int AgentShutdownMs = 20000;

/// Whether a guest agent has opened its port. Without this check every question to a guest without
/// an agent would take as long as the time limit.
bool hasGuestAgent(QmpClient &client)
{
    const Result<QJsonValue> reply = client.execute(u"query-chardev"_s, {}, 3000);
    const QJsonArray devices = reply ? reply->toArray() : QJsonArray();
    return std::ranges::any_of(devices, [](const QJsonValue &device) {
        const QJsonObject object = device.toObject();
        return object.value("label"_L1).toString() == u"guest-agent"_s && object.value("frontend-open"_L1).toBool();
    });
}

bool hasGuestAgent(const QString &runtimeDir)
{
    Result<QmpClient> client = openControl(runtimeDir, 3000);
    return client && hasGuestAgent(*client);
}

bool askAgentToShutDown(QmpClient &client, const QString &runtimeDir)
{
    if (!hasGuestAgent(client)) {
        return false;
    }
    Result<QemuGuestAgent> agent = QemuGuestAgent::connectTo(CommandLine::guestAgentSocket(runtimeDir));
    return agent && agent->shutDown().has_value();
}

/// Keeps the previous log of each serial port and helper as `<name>.1` (SER-3).
void rotateLogs(const VmConfig &config, const QString &vmFolder)
{
    QStringList logs;
    for (const SerialConfig &serial : config.serials) {
        logs.append(CommandLine::serialLogFile(vmFolder, serial.id));
    }
    for (const NicConfig &nic : config.nics) {
        logs.append(CommandLine::helperLogFile(vmFolder, nic.id));
    }
    logs.append(CommandLine::tpmLogFile(vmFolder));
    for (const QString &log : std::as_const(logs)) {
        if (QFileInfo::exists(log)) {
            QFile::remove(log + u".1"_s);
            QFile::rename(log, log + u".1"_s);
        }
    }
}

QString problemText(const CheckResult &problem)
{
    QString text = problem.title + u": "_s + problem.message;
    if (!problem.fix.isEmpty()) {
        text += u' ' + problem.fix;
    }
    return text;
}

/// Pulls the cables that are not plugged in (NIC-13). QEMU has no option for it at its start, but
/// this happens before any system in the guest has come far.
void pullCables(QmpClient &client, const VmConfig &config)
{
    for (const NicConfig &nic : config.nics) {
        if (!nic.cable) {
            (void)client.execute(u"set_link"_s, QJsonObject{{u"name"_s, QString(nic.id + u"-dev"_s)}, {u"up"_s, false}}, 5000);
        }
    }
}

bool isUnitAlive(UnitState state)
{
    return state != UnitState::Absent && state != UnitState::Inactive && state != UnitState::Failed;
}

QString missingFunctionsFile(const QString &runtimeDir)
{
    return QDir(runtimeDir).filePath(u"missing-functions"_s);
}

/// Keeps the chosen processor functions that QEMU could not give the guest, as far as that was not
/// known before the start (ADV-4).
void rememberMissingFunctions(QmpClient &client, const VmConfig &config, const QString &runtimeDir)
{
    if (config.cpu.features.isEmpty()) {
        return;
    }
    const Result<QJsonValue> cpus = client.execute(u"query-cpus-fast"_s);
    const QString path = cpus ? cpus->toArray().at(0).toObject().value("qom-path"_L1).toString() : QString();
    const Result<QJsonValue> reply = client.execute(u"qom-get"_s, {{u"path"_s, path}, {u"property"_s, u"unavailable-features"_s}});
    if (!reply) {
        return;
    }
    QSet<QString> unavailable;
    const QJsonArray names = reply->toArray();
    for (const auto &name : names) {
        unavailable.insert(Processor::functionKey(name.toString()));
    }
    const QStringList known = config.machine.accel == Accel::Kvm ? Processor::missingFunctions(config.cpu, HostUse::thisComputer().root) : QStringList();
    QStringList missing;
    for (const CpuFeature &feature : config.cpu.features) {
        if (feature.enabled && unavailable.contains(Processor::functionKey(feature.name)) && !known.contains(feature.name)) {
            missing.append(feature.name);
        }
    }
    if (!missing.isEmpty()) {
        (void)writeFileAtomic(missingFunctionsFile(runtimeDir), missing.join(u", "_s).toLatin1());
    }
}

/// D101: a switch of an older version runs on after an upgrade, and does not know the cards of this one.
QStringList deadNetworks(const VmConfig &config, const QString &runtimeDir)
{
    QStringList texts;
    const Result<RunningConfig> running = RunningConfig::load(runtimeDir);
    for (const NicConfig &nic : running ? running->config.nics : config.nics) {
        if (nic.backend == NicBackend::Internal && QFileInfo::exists(CommandLine::cardRequestFile(runtimeDir, config.uuid, nic))
            && !QFileInfo::exists(CommandLine::cardSocket(runtimeDir, config.uuid, nic))) {
            texts.append(i18n(
                "%1 has no connection: the internal network %2 was started by an older version of this application. Shut down all virtual machines in it once.",
                nic.id,
                nic.network));
        }
    }
    return texts;
}

/// The shared folders whose program is gone, which the guest cannot get back before its next start (SHR-6).
QStringList stoppedFolders(const VmConfig &config, const QString &runtimeDir)
{
    QStringList warnings;
    if (!Hardware::needsSharedMemory(config)) {
        return warnings;
    }
    Result<QmpClient> client = openControl(runtimeDir, 3000);
    const Result<QJsonValue> reply = client ? client->execute(u"query-chardev"_s, {}, 3000) : Result<QJsonValue>(fail(client.error()));
    const QJsonArray devices = reply ? reply->toArray() : QJsonArray();
    for (const auto &device : devices) {
        const QString id = device.toObject().value("label"_L1).toString();
        const auto folder = std::ranges::find(config.sharedFolders, id, &SharedFolderConfig::id);
        if (folder != config.sharedFolders.end() && device.toObject().value("filename"_L1).toString().startsWith("disconnected:"_L1)) {
            warnings.append(
                i18n("The program that serves the shared folder %1 has stopped. The guest gets the folder back after the VM was shut down and started again.",
                     folder->name));
        }
    }
    return warnings;
}

/// Devices of the settings come as soon as they are there. Without the watcher the VM just runs without them.
void startWatchers(const VmConfig &config, const QString &folder)
{
    if (const Status started = UnattendedInstall::startWatcher(config, folder); !started) {
        logLine(started.error().fullText());
    }
    if (const Status started = FirstStart::startWatcher(config, folder); !started) {
        logLine(started.error().fullText());
    }
    if (const Status started = UsbControl::startWatcher(config); !started) {
        logLine(started.error().fullText());
    }
}

UnitState stateOrAbsent(const QString &unit)
{
    return Systemd::state(unit).value_or(UnitState::Absent);
}

bool isMicrosoftWindows(const VmConfig &config)
{
    const std::optional<OsEntry> system = OsList::find(config.os);
    return config.cpu.hyperv || (system && system->family == OsFamily::Windows);
}

} // namespace

QString toString(VmState state)
{
    switch (state) {
    case VmState::Stopped:
        return u"stopped"_s;
    case VmState::Starting:
        return u"starting"_s;
    case VmState::Running:
        return u"running"_s;
    case VmState::Paused:
        return u"paused"_s;
    case VmState::Stopping:
        return u"stopping"_s;
    }
    return {};
}

CommandLine::HelperPrograms helperPrograms()
{
    return {Paths::passtBinary(), Paths::swtpmBinary(), Paths::launcherBinary(), Paths::virtiofsdBinary()};
}

GenContext generationContext(const VmConfig &config, const QString &folder, const QString &runtimeDir)
{
    GenContext context{folder, runtimeDir};
    // Anything missing here is reported by the preflight checks.
    if (config.uefi) {
        if (const Result<UefiImage> image = UefiImages::forVm(config, UefiImages::available())) {
            context.uefiCodeFile = image->codeFile;
            context.uefiCodeFormat = image->codeFormat;
        }
    }
    context.throwaway = Throwaway::isActive(runtimeDir);
    context.userId = ::getuid();
    context.groupId = ::getgid();
    context.vhostNet = HostCheck::hasVhostNet();
    context.pipewire = config.sound.output == SoundOutput::PipeWire && HostCheck::canPlaySound();
    // An unusable QEMU is reported by the preflight checks, not here.
    if (const Result<QemuInfo> qemu = QemuProbe::cached(Paths::qemuBinary())) {
        context.dbusDisplay = qemu->hasDbusDisplay();
        // An older QEMU refuses to start with a name that it does not know.
        context.withoutMbec = config.machine.accel == Accel::Kvm && isMicrosoftWindows(config) && qemu->cpuFunctions.contains(Mbec);
    }
    if (config.video.acceleration) {
        context.renderNode = HostCards::renderNode(config.video, HostCards::renderers(HostUse::thisComputer()));
    }
    return context;
}

namespace VmControl
{

QList<UnitSpec> networkSwitches(const VmConfig &config, const QString &runtimeDir)
{
    QList<UnitSpec> units;
    for (const NicConfig &nic : config.nics) {
        const QString name = Paths::networkUnitName(nic.network);
        if (nic.backend != NicBackend::Internal || std::ranges::contains(units, name, &UnitSpec::name)) {
            continue;
        }
        UnitSpec unit;
        unit.name = name;
        unit.description = i18n("Internal network %1 of virtual machines", nic.network);
        unit.execStart = {Paths::switchBinary(), CommandLine::networkSocket(runtimeDir, nic.network)};
        if (!nic.hostInterface.isEmpty()) {
            unit.execStart << u"--tap"_s << nic.hostInterface;
        }
        unit.timeoutStopSec = 10;
        unit.slice = u"app-plasmavm.slice"_s;
        unit.notifies = true;
        unit.shared = true;
        units.append(unit);
    }
    return units;
}

Status prepareNetworks(const VmConfig &config, const QString &runtimeDir)
{
    const auto isInternal = [](const NicConfig &nic) {
        return nic.backend == NicBackend::Internal;
    };
    if (std::ranges::any_of(config.nics, isInternal)) {
        const QString folder = QFileInfo(CommandLine::networkSocket(runtimeDir, u"x"_s)).path();
        if (!QDir().mkpath(folder)) {
            return fail(ErrorCode::Io, i18n("Cannot create the folder for internal networks %1.", folder));
        }
    }
    for (const NicConfig &nic : config.nics) {
        if (!isInternal(nic)) {
            continue;
        }
        if (const Status written = writeFileAtomic(CommandLine::cardRequestFile(runtimeDir, config.uuid, nic), CommandLine::cardRequest(nic.port)); !written) {
            return written;
        }
    }
    return {};
}

LaunchPlan launchPlan(const KnownVm &vm, const QString &runtimeDir, const QList<MemoryModule> &modules)
{
    GenContext context = generationContext(vm.validConfig(), vm.folder, runtimeDir);
    context.modules = modules;
    LaunchPlan plan;
    plan.vmUuid = vm.validConfig().uuid;
    plan.vmFolder = vm.folder;
    plan.shutdownTimeoutSec = vm.validConfig().lifecycle.shutdownTimeoutSec;
    plan.helpers = CommandLine::helperCommands(vm.validConfig(), context, helperPrograms());
    plan.bridgePorts = CommandLine::bridgePorts(vm.validConfig(), context);
    plan.bridgeHelper = plan.bridgePorts.isEmpty() ? QString() : Paths::bridgeHelper();
    plan.physicalDisks = CommandLine::physicalDiskFiles(vm.validConfig());
    plan.cards = CommandLine::cardRequests(vm.validConfig());
    plan.lockedMiB = plan.cards.isEmpty() ? 0 : CommandLine::lockedMiB(vm.validConfig());
    plan.diskKeyFd = CommandLine::needsDiskKey(vm.validConfig()) ? CommandLine::DiskKeyFd : -1;
    plan.streamProperties = CommandLine::streamProperties(vm.validConfig(), context);
    plan.qemuProgram = Paths::qemuBinary();
    plan.qemuArguments = CommandLine::qemuArguments(vm.validConfig(), context);
    return plan;
}

void markPaused(const QString &runtimeDir)
{
    touch(runtimeDir, LoadedPausedMarker);
}

void removeRuntimeDir(const QUuid &uuid)
{
    // The path is rebuilt from the parsed UUID, never taken from a file, so nothing
    // outside the application's runtime directory can be removed here.
    const Result<QString> runtimeDir = Paths::runtimeDir(uuid);
    if (runtimeDir && !uuid.isNull()) {
        QDir networks(QFileInfo(CommandLine::networkSocket(*runtimeDir, u"x"_s)).path());
        const QStringList requests = networks.entryList({CommandLine::cardRequestPattern(uuid)}, QDir::Files);
        for (const QString &request : requests) {
            networks.remove(request);
        }
        QDir(*runtimeDir).removeRecursively();
        MemoryBlocks::dropUnused();
    }
}

Result<VmState> state(const VmConfig &config)
{
    const QString unit = Paths::unitName(config.uuid);
    const Result<UnitState> unitState = Systemd::state(unit);
    if (!unitState) {
        return fail(unitState.error());
    }
    switch (*unitState) {
    case UnitState::Absent:
    case UnitState::Inactive:
    case UnitState::Failed:
        return VmState::Stopped;
    case UnitState::Activating:
        return VmState::Starting;
    case UnitState::Deactivating:
        return VmState::Stopping;
    case UnitState::Active:
        break;
    }

    const Result<QString> runtimeDir = Paths::runtimeDir(config.uuid);
    if (!runtimeDir) {
        return VmState::Running;
    }
    Result<QmpClient> client = openControl(*runtimeDir, 3000);
    if (!client) {
        // The monitor is not up yet, or busy; the unit state is the best answer available.
        return QFileInfo::exists(CommandLine::controlMonitorSocket(*runtimeDir)) ? VmState::Running : VmState::Starting;
    }
    const Result<GuestStatus> guest = queryGuest(*client);
    if (!guest) {
        return VmState::Running;
    }
    if (guest->running) {
        return VmState::Running;
    }
    if (guest->status == u"prelaunch"_s && exists(*runtimeDir, LoadedPausedMarker)) {
        return VmState::Paused;
    }
    if (guest->status == u"prelaunch"_s || guest->status == u"inmigrate"_s) {
        return VmState::Starting;
    }
    return VmState::Paused;
}

bool hasPendingChanges(const KnownVm &vm, const QString &runtimeDir)
{
    const LaunchPlan fresh = launchPlan(vm, runtimeDir);
    if (const Result<RunningConfig> hardware = RunningConfig::load(runtimeDir); hardware && hardware->config.hostShare != vm.validConfig().hostShare) {
        return true;
    }
    // What runs now, as a start would make it: devices that were added meanwhile look the same as
    // after a start. A VM that an older version started has only its launch plan.
    Result<LaunchPlan> running = LaunchPlan::load(runtimeDir);
    if (const Result<RunningConfig> hardware = RunningConfig::load(runtimeDir)) {
        KnownVm present = vm;
        present.config = hardware->config;
        // A controller that lost its last disk stays until the VM is off, which is nothing to wait for.
        const bool controllerUsed = std::ranges::contains(present.config->disks, DiskBus::VirtioScsi, &DiskConfig::bus);
        if (!controllerUsed && vm.config && !vm.config->scsiController) {
            present.config->scsiController.reset();
        }
        running = launchPlan(present, runtimeDir);
    }
    return running
        && (running->helpers != fresh.helpers || running->bridgePorts != fresh.bridgePorts || running->physicalDisks != fresh.physicalDisks
            || running->cards != fresh.cards || running->qemuArguments != fresh.qemuArguments);
}

Result<VmStatus> status(const KnownVm &vm)
{
    VmStatus result;
    if (!vm.config) {
        return fail(ErrorCode::InvalidConfig,
                    i18n("The configuration of this virtual machine cannot be read."),
                    vm.error ? QStringList{vm.error->fullText()} : QStringList{});
    }
    const VmConfig &config = *vm.config;

    const Result<VmState> current = state(config);
    if (!current) {
        return fail(current.error());
    }
    result.state = *current;

    if (const Result<LastExit> lastExit = LastExit::load(vm.folder)) {
        result.lastExit = *lastExit;
    }

    result.installation = UnattendedState::load(vm.folder);

    std::optional<QemuInfo> qemu;
    if (const Result<QemuInfo> info = QemuProbe::cached(Paths::qemuBinary())) {
        qemu = *info;
    }
    result.warnings = HostCheck::warnings(config, qemu);

    if (result.state == VmState::Running || result.state == VmState::Paused) {
        if (const Result<QString> runtimeDir = Paths::runtimeDir(config.uuid)) {
            result.pendingChanges = hasPendingChanges(vm, *runtimeDir);
            result.warnings += stoppedFolders(config, *runtimeDir);
            result.throwaway = Throwaway::isActive(*runtimeDir);
            result.captures = Capture::all(*runtimeDir);
            result.warnings += deadNetworks(config, *runtimeDir);
            if (const Result<QByteArray> missing = readFileLimited(missingFunctionsFile(*runtimeDir), 4096)) {
                result.warnings.append(
                    i18n("The guest runs without these processor functions, which QEMU could not give it: %1", QString::fromLatin1(*missing)));
            }
            if (const Result<UsbControl::State> usb = UsbControl::State::load(*runtimeDir)) {
                result.warnings += usb->problems.values();
            }
            if (result.state == VmState::Paused) {
                Result<QmpClient> client = openControl(*runtimeDir, 3000);
                if (client) {
                    if (const Result<GuestStatus> guest = queryGuest(*client); guest && guest->status != u"paused"_s && guest->status != u"prelaunch"_s) {
                        result.guestStatus = guest->status;
                        result.warnings.append(i18n("QEMU reports the guest as \"%1\".", guest->status));
                    }
                }
            }
        }
    }
    return result;
}

Status start(const KnownVm &vm, const QList<KnownVm> &all, const std::optional<SavedState> &saved, Keep keep)
{
    if (const QStringList things = LocalAccess::open(vm.folder, vm.validConfig()); !things.isEmpty()) {
        return fail(ErrorCode::Preflight,
                    i18n("The settings of %1 name things of this computer that nobody agreed to here. Start it once in the application or with \"plasma-vm "
                         "start\" and agree.",
                         vm.validConfig().name),
                    things);
    }
    const QList<CheckResult> problems = HostCheck::preflight(vm, all);
    if (!problems.isEmpty()) {
        QStringList details;
        for (const CheckResult &problem : problems) {
            details.append(problemText(problem));
        }
        return fail(ErrorCode::Preflight, i18n("The virtual machine cannot be started."), details);
    }
    const VmConfig &config = vm.validConfig();
    const QString unit = Paths::unitName(config.uuid);
    if (keep == Keep::Changes && !saved && Systemd::state(unit).value_or(UnitState::Active) == UnitState::Absent) {
        AutoSnapshots::beforeStart(vm);
    }
    if (keep == Keep::Nothing) {
        if (const Status installed = UnattendedInstall::checkReady(vm.folder, config.name); !installed) {
            return installed;
        }
    }

    const Result<QString> runtimeDir = Paths::runtimeDir(config.uuid);
    const Result<QString> runtimeBase = Paths::runtimeBaseDir();
    if (!runtimeDir || !runtimeBase) {
        return fail(runtimeDir ? runtimeBase.error() : runtimeDir.error());
    }

    QDateTime startTime;
    {
        // One start at a time per VM (LIFE-11): the state check, the preparation of the
        // runtime directory and the creation of the unit happen under the folder lock.
        const Result<FolderLock> lock = FolderLock::acquire(vm.folder, 30000);
        if (!lock) {
            return fail(lock.error());
        }
        // Another program can have changed it while this one waited, such as a clone that took over its disks.
        const Result<VmConfig> present = VmStore::load(vm.folder);
        if (!present) {
            return fail(present.error());
        }
        if (present->uuid != config.uuid || present->revision != config.revision) {
            return fail(ErrorCode::WrongState, i18n("%1 was changed by another program just now. Try again.", config.name));
        }
        const Result<UnitState> unitState = Systemd::state(unit);
        if (!unitState) {
            return fail(unitState.error());
        }
        if (*unitState != UnitState::Absent && *unitState != UnitState::Inactive && *unitState != UnitState::Failed) {
            return fail(ErrorCode::WrongState, i18n("The virtual machine %1 is already running.", config.name));
        }

        if (const Status whole = Snapshots::checkFinished(vm.folder); !whole) {
            return whole;
        }
        if (const Status room = Browsing::makeRoom(vm); !room) {
            return room;
        }
        // Before anything of the VM starts (STO-14).
        if (const Status opens = EncryptedDisks::check(vm.folder, config); !opens) {
            return opens;
        }

        // QEMU would write what the guest prints wherever a link in a copied folder points.
        if (const QFileInfo printed(CommandLine::printFile(vm.folder));
            config.parallelPort && (printed.isSymLink() || (printed.exists() && !printed.isFile()))) {
            return fail(ErrorCode::Preflight, i18n("%1 is not a usual file, so the parallel port cannot print to it. Remove it first.", printed.filePath()));
        }

        // Leftovers of a crash or reboot are removed first (LIFE-15).
        VmControl::removeRuntimeDir(config.uuid);
        if (const Status removed = Throwaway::remove(vm.folder); !removed) {
            return removed;
        }
        if (!QDir().mkpath(*runtimeDir)) {
            return fail(ErrorCode::Io, i18n("Cannot create the runtime directory %1.", *runtimeDir));
        }
        const QFileDevice::Permissions ownerOnly = QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner;
        QFile::setPermissions(*runtimeBase, ownerOnly);
        QFile::setPermissions(*runtimeDir, ownerOnly);

        if (!QDir(vm.folder).mkpath(QString(VmStore::LogsDirName))) {
            return fail(ErrorCode::Io, i18n("Cannot create the logs folder in %1.", vm.folder));
        }
        rotateLogs(config, vm.folder);
        if (config.tpm.enabled) {
            if (!QDir(vm.folder).mkpath(QString(VmStore::TpmDirName))) {
                return fail(ErrorCode::Io, i18n("Cannot create the folder for the TPM in %1.", vm.folder));
            }
            QFile::setPermissions(CommandLine::tpmStateDir(vm.folder), ownerOnly);
            if (!QFile::link(vm.folder, CommandLine::folderLink(*runtimeDir))) {
                return fail(ErrorCode::Io, i18n("Cannot create a link in the runtime directory %1.", *runtimeDir));
            }
        }

        if (!config.memoryBlock.name.isEmpty()) {
            if (const Status made = MemoryBlocks::prepare(config.memoryBlock, *runtimeDir); !made) {
                VmControl::removeRuntimeDir(config.uuid);
                return made;
            }
        }
        if (config.smartcard.source == CardSource::Certificates && !QFile::link(config.smartcard.folder, CommandLine::certificatesLink(*runtimeDir))) {
            return fail(ErrorCode::Io, i18n("Cannot create a link in the runtime directory %1.", *runtimeDir));
        }

        auto undoThrowaway = qScopeGuard([&vm] {
            (void)Throwaway::remove(vm.folder);
        });
        if (keep == Keep::Nothing) {
            Status ready = Throwaway::prepare(vm.folder, config);
            if (ready) {
                ready = Throwaway::markActive(*runtimeDir);
            }
            if (!ready) {
                VmControl::removeRuntimeDir(config.uuid);
                return ready;
            }
        }

        const RunningConfig hardware{config, saved ? saved->modules : QList<MemoryModule>(), Hardware::needsSharedMemory(config)};
        LaunchPlan plan = launchPlan(vm, *runtimeDir, hardware.modules);
        if (saved) {
            // The guest stands still until its state is there.
            plan.qemuArguments << u"-S"_s;
        }
        const QString planPath = LaunchPlan::filePath(*runtimeDir);
        if (const Status written = writeFileAtomic(planPath, plan.toJson()); !written) {
            VmControl::removeRuntimeDir(config.uuid);
            return written;
        }
        if (const Status written = hardware.save(*runtimeDir); !written) {
            VmControl::removeRuntimeDir(config.uuid);
            return written;
        }
        QFile::setPermissions(planPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner);

        UnitSpec spec;
        spec.name = unit;
        spec.description = i18n("Virtual machine %1", config.name);
        spec.execStart = {Paths::launcherBinary(), planPath};
        spec.execStop = {Paths::cliBinary(), u"internal"_s, u"unit-stop"_s, Paths::uuidText(config.uuid)};
        spec.execStopPost = {Paths::cliBinary(), u"internal"_s, u"unit-cleanup"_s, Paths::uuidText(config.uuid)};
        spec.timeoutStopSec = config.lifecycle.shutdownTimeoutSec + StopMarginSec;
        spec.workingDirectory = vm.folder;
        spec.slice = u"app-plasmavm.slice"_s;
        spec.companions = networkSwitches(config, *runtimeDir);
        spec.companions.append(SleepGuard::unit());
        spec.environment = HostUse::unitEnvironment();
        spec.cpuLimitPercent = config.hostShare.limitPercent;
        spec.cpus = config.hostShare.cpus;
        if (const Status prepared = prepareNetworks(config, *runtimeDir); !prepared) {
            return prepared;
        }

        std::shared_ptr<SecretFile> key;
        if (plan.diskKeyFd >= 0) {
            const Result<QByteArray> password = DiskKey::needed();
            Result<std::shared_ptr<SecretFile>> made = password ? SecretFile::create(*password) : fail(password.error());
            if (!made) {
                VmControl::removeRuntimeDir(config.uuid);
                return fail(made.error());
            }
            key = *made;
            spec.standardInput = key->descriptor();
        }

        startTime = QDateTime::currentDateTime();
        if (const Status started = Systemd::startTransient(spec, UnitJobTimeoutMs); !started) {
            VmControl::removeRuntimeDir(config.uuid);
            return fail(ErrorCode::Failure, i18n("The virtual machine %1 could not be started.", config.name), {started.error().fullText()});
        }
        // From here on the clean-up of the unit does it.
        undoThrowaway.dismiss();
    }

    // The unit exists. Wait until QEMU answers and reports the guest as running; a unit
    // that disappears meanwhile means a helper or QEMU failed (LIFE-4).
    // For each whole disk the user may have to give the password.
    const auto passwords = std::ranges::count_if(config.disks,
                                                 [](const DiskConfig &disk) {
                                                     return disk.physical.has_value();
                                                 })
        + (config.cards.isEmpty() ? 0 : 1);
    // An encrypted disk takes a moment to open, by design.
    constexpr qint64 DecryptMs = 10000;
    const qint64 timeoutMs =
        StartTimeoutMs + (passwords * DiskAccess::PasswordTimeoutMs) + (std::ranges::count(config.disks, true, &DiskConfig::encrypted) * DecryptMs);
    const QDeadlineTimer deadline(timeoutMs);
    while (!deadline.hasExpired()) {
        const UnitState unitState = stateOrAbsent(unit);
        if (unitState == UnitState::Absent || unitState == UnitState::Inactive || unitState == UnitState::Failed) {
            QStringList details = Systemd::journalTail(unit, startTime.addSecs(-1));
            if (details.isEmpty()) {
                details.append(i18n("No output was recorded. See: journalctl --user -u %1", unit));
            }
            return fail(ErrorCode::Failure, i18n("The virtual machine %1 did not start.", config.name), details);
        }
        if (QFileInfo::exists(CommandLine::controlMonitorSocket(*runtimeDir))) {
            Result<QmpClient> client = openControl(*runtimeDir, 2000);
            if (client) {
                const Result<GuestStatus> guest = queryGuest(*client);
                if (guest) {
                    rememberMissingFunctions(*client, config, *runtimeDir);
                    if (CommandLine::needsDiskKey(config)) {
                        // QEMU has what it needs of it.
                        (void)client->execute(u"object-del"_s, {{u"id"_s, QString(CommandLine::DiskKeyObject)}});
                    }
                }
                if (guest && saved) {
                    if (const Status loaded = saved->load(*client); !loaded) {
                        (void)client->execute(u"quit"_s, {}, 3000);
                        (void)Systemd::stop(unit, UnitJobTimeoutMs);
                        return loaded;
                    }
                    pullCables(*client, config);
                    startWatchers(config, vm.folder);
                    return {};
                }
                if (guest && (guest->running || guest->status == u"paused"_s)) {
                    pullCables(*client, config);
                    startWatchers(config, vm.folder);
                    return {};
                }
            }
        }
        QThread::msleep(100);
    }

    (void)Systemd::kill(unit);
    (void)Systemd::stop(unit, UnitJobTimeoutMs);
    return fail(ErrorCode::Timeout, i18n("The virtual machine %1 did not come up within %2 seconds and was stopped.", config.name, timeoutMs / 1000));
}

Status stop(const KnownVm &vm, bool force)
{
    if (!vm.config) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration of this virtual machine cannot be read."));
    }
    const VmConfig &config = *vm.config;
    const QString unit = Paths::unitName(config.uuid);
    const Result<UnitState> unitState = Systemd::state(unit);
    if (!unitState) {
        return fail(unitState.error());
    }
    if (*unitState == UnitState::Absent || *unitState == UnitState::Inactive || *unitState == UnitState::Failed) {
        return fail(ErrorCode::WrongState, i18n("The virtual machine %1 is not running.", config.name));
    }

    if (force) {
        bool quitAccepted = false;
        if (const Result<QString> runtimeDir = Paths::runtimeDir(config.uuid)) {
            touch(*runtimeDir, StopForcedMarker);
            Result<QmpClient> client = openControl(*runtimeDir, 2000);
            if (client) {
                const Result<QJsonValue> quit = client->execute(u"quit"_s, {}, 3000);
                // QEMU may exit before it answers, which shows as a closed connection.
                quitAccepted = quit.has_value() || quit.error().code == ErrorCode::Io;
            }
        }
        // After an accepted quit the unit still runs its cleanup command, which records
        // the result. Killing the unit now would kill that command too.
        const QDeadlineTimer deadline(quitAccepted ? 15000 : 0);
        while (isUnitAlive(stateOrAbsent(unit)) && !deadline.hasExpired()) {
            QThread::msleep(50);
        }
        if (isUnitAlive(stateOrAbsent(unit))) {
            (void)Systemd::kill(unit);
        }
        return Systemd::stop(unit, UnitJobTimeoutMs);
    }

    // The unit's own stop command does the graceful shutdown, so every route to a stop
    // behaves the same (LIFE-8).
    const int timeoutMs = (config.lifecycle.shutdownTimeoutSec + StopMarginSec + 15) * 1000;
    return Systemd::stop(unit, timeoutMs);
}

Status pause(const KnownVm &vm)
{
    return controlCommand(vm, u"stop"_s);
}

Status resume(const KnownVm &vm)
{
    return controlCommand(vm, u"cont"_s);
}

Status reset(const KnownVm &vm)
{
    return controlCommand(vm, u"system_reset"_s);
}

Status setCable(const KnownVm &vm, const QString &nicId, bool pluggedIn)
{
    return controlCommand(vm, u"set_link"_s, QJsonObject{{u"name"_s, QString(nicId + u"-dev"_s)}, {u"up"_s, pluggedIn}});
}

Status setGuestMemory(const KnownVm &vm, qint64 sizeMiB)
{
    if (!vm.config) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration of this virtual machine cannot be read."));
    }
    if (!vm.config->memory.balloon) {
        return fail(ErrorCode::WrongState,
                    i18n("%1 has no memory balloon. Switch it on in its settings and start the virtual machine again.", vm.config->name));
    }
    if (sizeMiB < MinGuestMemoryMiB || sizeMiB > vm.config->memory.sizeMiB) {
        return fail(ErrorCode::Usage, i18n("The memory must be between %1 and %2 MiB.", MinGuestMemoryMiB, vm.config->memory.sizeMiB));
    }
    return controlCommand(vm, u"balloon"_s, QJsonObject{{u"value"_s, sizeMiB * 1024 * 1024}});
}

QString topNodeOf(QmpClient &client, const QString &diskId)
{
    const QString limit = diskId + u"-limit"_s;
    const Result<QJsonValue> reply = client.execute(u"query-named-block-nodes"_s, {{u"flat"_s, true}});
    const QJsonArray nodes = reply ? reply->toArray() : QJsonArray();
    const bool hasLimit = std::ranges::any_of(nodes, [&limit](const QJsonValue &node) {
        return node.toObject().value("node-name"_L1).toString() == limit;
    });
    return hasLimit ? limit : diskId;
}

Status growDisk(const KnownVm &vm, const QString &diskId, qint64 sizeBytes)
{
    const VmConfig &config = vm.validConfig();
    const Result<QString> runtimeDir = Paths::runtimeDir(config.uuid);
    Result<QmpClient> client = runtimeDir ? openControl(*runtimeDir, 10000) : fail(runtimeDir.error());
    if (!client) {
        return fail(client.error());
    }
    // A speed limit in front of the image has to learn the new size too, and passes it on.
    const QJsonObject arguments{{u"node-name"_s, topNodeOf(*client, diskId)}, {u"size"_s, sizeBytes}};
    const Result<QJsonValue> grown = client->execute(u"block_resize"_s, arguments);
    return grown ? Status{} : Status(fail(grown.error()));
}

GuestFacts guestFacts(const VmConfig &config)
{
    const Result<QString> runtimeDir = Paths::runtimeDir(config.uuid);
    if (!config.agents.qemu || !runtimeDir || !hasGuestAgent(*runtimeDir)) {
        return {};
    }
    Result<QemuGuestAgent> agent = QemuGuestAgent::connectTo(CommandLine::guestAgentSocket(*runtimeDir));
    return agent ? agent->facts() : GuestFacts{};
}

int unitStop(const QString &uuidText)
{
    const QUuid uuid = QUuid::fromString(uuidText);
    const Result<QString> runtimeDir = Paths::runtimeDir(uuid);
    if (uuid.isNull() || !runtimeDir) {
        logLine(i18n("Stop command: no usable VM identifier or runtime directory."));
        return 0;
    }
    if (!QFileInfo::exists(CommandLine::controlMonitorSocket(*runtimeDir))) {
        // QEMU already ended on its own.
        return 0;
    }
    int timeoutSec = 90;
    if (const Result<LaunchPlan> plan = LaunchPlan::load(*runtimeDir)) {
        timeoutSec = plan->shutdownTimeoutSec;
    }

    // Somebody else can be busy with the VM: a snapshot, or a guest that has to release a device. Ending
    // QEMU would be a power cut in the middle of that, so this waits as long as it may.
    const QDeadlineTimer deadline{std::chrono::seconds(timeoutSec)};
    const int patienceForLock = exists(*runtimeDir, StopForcedMarker) ? 10000 : std::max(5, timeoutSec - 10) * 1000;
    Result<QmpClient> client = openControl(*runtimeDir, patienceForLock);
    // The guest gets at least 10 seconds of its own, or all of a shorter limit.
    timeoutSec = std::max(std::min(timeoutSec, 10), static_cast<int>(deadline.remainingTime() / 1000));
    if (!client) {
        if (client.error().code != ErrorCode::NotFound) {
            logLine(i18n("Stop command: cannot reach QEMU (%1); it will be terminated.", client.error().message));
            touch(*runtimeDir, StopTimeoutMarker);
        }
        return 0;
    }
    if (exists(*runtimeDir, StopForcedMarker)) {
        (void)client->execute(u"quit"_s, {}, 3000);
        return 0;
    }

    touch(*runtimeDir, StopRequestedMarker);
    if (const Result<GuestStatus> guest = queryGuest(*client); guest && !guest->running) {
        // A paused guest cannot react to the power button.
        (void)client->execute(u"cont"_s, {}, 5000);
    }
    if (askAgentToShutDown(*client, *runtimeDir)) {
        // The power button follows when the agent said yes and nothing came of it (AGT-7).
        const int patienceMs = std::min(timeoutSec * 1000 / 2, AgentShutdownMs);
        if (const Result<bool> closed = client->waitForClose(patienceMs); closed && *closed) {
            return 0;
        }
        timeoutSec -= patienceMs / 1000;
    }
    const Result<QJsonValue> pressed = client->execute(u"system_powerdown"_s, {}, 5000);
    if (!pressed) {
        logLine(i18n("Stop command: QEMU did not accept the shutdown request (%1); it will be terminated.", pressed.error().message));
        touch(*runtimeDir, StopTimeoutMarker);
        return 0;
    }
    const Result<bool> closed = client->waitForClose(timeoutSec * 1000);
    if (!closed || !*closed) {
        logLine(i18n("The guest did not shut down within %1 seconds; it is powered off now.", timeoutSec));
        touch(*runtimeDir, StopTimeoutMarker);
    }
    return 0;
}

int unitCleanup(const QString &uuidText)
{
    const QUuid uuid = QUuid::fromString(uuidText);
    const Result<QString> runtimeDir = Paths::runtimeDir(uuid);
    if (uuid.isNull() || !runtimeDir) {
        return 0;
    }

    LastExit exit;
    exit.time = QDateTime::currentDateTimeUtc();
    // Round to whole seconds, which is what the stored text keeps.
    exit.time = QDateTime::fromSecsSinceEpoch(exit.time.toSecsSinceEpoch(), QTimeZone::UTC);
    exit.serviceResult = qEnvironmentVariable("SERVICE_RESULT", u"unknown"_s).left(64);
    exit.exitCode = qEnvironmentVariable("EXIT_CODE").left(64);
    exit.exitStatus = qEnvironmentVariable("EXIT_STATUS").left(64);
    if (exists(*runtimeDir, StopForcedMarker)) {
        exit.reason = LastExit::Reason::Forced;
    } else if (exists(*runtimeDir, StopTimeoutMarker)) {
        exit.reason = LastExit::Reason::Timeout;
    } else if (exists(*runtimeDir, StopRequestedMarker)) {
        exit.reason = LastExit::Reason::Requested;
    }

    if (const Result<LaunchPlan> plan = LaunchPlan::load(*runtimeDir)) {
        // Only record into a folder that still holds this VM.
        const Result<VmConfig> config = VmStore::load(plan->vmFolder);
        if (config && config->uuid == uuid) {
            QDir(plan->vmFolder).mkpath(QString(VmStore::LogsDirName));
            if (const Status written = writeFileAtomic(LastExit::filePath(plan->vmFolder), exit.toJson()); !written) {
                logLine(written.error().message);
            }
            UnattendedInstall::tidy(plan->vmFolder);
            FirstStart::ended(plan->vmFolder, *runtimeDir);
            if (Throwaway::isActive(*runtimeDir)) {
                if (const Status removed = Throwaway::remove(plan->vmFolder); !removed) {
                    logLine(removed.error().message);
                }
            }
        }
    }
    VmControl::removeRuntimeDir(uuid);
    return 0;
}

} // namespace VmControl

} // namespace PlasmaVm
