// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "snapshot/snapshots.h"

#include "browse/browsing.h"
#include "config/hardware.h"
#include "config/vmstore.h"
#include "lifecycle/hotplug.h"
#include "lifecycle/runningconfig.h"
#include "lifecycle/throwaway.h"
#include "lifecycle/usbcontrol.h"
#include "lifecycle/vmcontrol.h"
#include "manage/encrypteddisks.h"
#include "manage/templates.h"
#include "manage/vmmanager.h"
#include "qemu/commandline.h"
#include "qemu/qemuimg.h"
#include "qmp/qmpclient.h"
#include "registry/localaccess.h"
#include "unattended/firststart.h"
#include "unattended/unattendedinstall.h"
#include "util/fileio.h"
#include "util/paths.h"
#include "util/process.h"

#include <KLocalizedString>

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QThread>
#include <QTimeZone>

#include <algorithm>
#include <functional>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Snapshots
{

namespace
{

/// QEMU answers nothing while it writes the memory of the guest, which may go to a slow disk.
constexpr int JobTimeoutMs = 60 * 60 * 1000;
constexpr int ImageTimeoutMs = 10 * 60 * 1000;
constexpr int FreezeTimeoutMs = 60000;

constexpr QLatin1StringView VariablesNode("uefi-vars");
constexpr QLatin1StringView VariablesCopy("uefi-vars.copy");

QString snapshotFolder(const QString &vmFolder, const QString &id)
{
    return QDir(folder(vmFolder)).filePath(id);
}

/// An image that is part of a snapshot, and its name in a running QEMU.
struct Image {
    QString node;
    QString path;
    QString format;
};

bool hasQcow2Variables(const VmConfig &config)
{
    return config.uefi && config.uefi->format == DiskFormat::Qcow2;
}

/// The images that a snapshot of this hardware covers. The first one is the place of the running
/// state. The variables are not first: their image is small and may be replaced.
QList<Image> imagesOf(const VmConfig &config, const QString &vmFolder)
{
    QList<Image> images;
    for (const DiskConfig &disk : config.disks) {
        if (!disk.readOnly) {
            images.append({disk.id, VmStore::resolvePath(vmFolder, disk.file), QemuImg::formatOf(disk)});
        }
    }
    if (config.uefi && config.uefi->format == DiskFormat::Qcow2) {
        images.append({QString(VariablesNode), VmStore::resolvePath(vmFolder, config.uefi->variables), u"qcow2"_s});
    }
    return images;
}

/// The image that gets the memory of the guest. That has what the guest read from its encrypted disks,
/// so it goes into one of those when there is one (STO-11).
QString stateNode(const QList<Image> &images)
{
    const auto encrypted = std::ranges::find(images, QString(QemuImg::EncryptedFormat), &Image::format);
    return encrypted != images.end() ? encrypted->node : images.constFirst().node;
}

QString diskObstacle(const VmConfig &config)
{
    bool writable = false;
    for (const DiskConfig &disk : config.disks) {
        if (disk.physical) {
            return i18n("%1 is a physical disk, which cannot go back to an earlier state. A VM with one cannot have snapshots.", disk.id);
        }
        if (!disk.readOnly && disk.format != DiskFormat::Qcow2) {
            return i18n("The disk %1 is a raw image, which cannot hold snapshots. Only qcow2 images can.", disk.id);
        }
        writable = writable || !disk.readOnly;
    }
    return writable ? QString() : i18n("The VM has no disk that it can write to, so there is nothing to keep.");
}

Status copyFolder(const QString &from, const QString &to)
{
    if (!QDir().mkpath(to)) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1.", to));
    }
    QFile::setPermissions(to, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    const QFileInfoList files = QDir(from).entryInfoList(QDir::Files | QDir::NoSymLinks | QDir::Hidden);
    for (const QFileInfo &file : files) {
        if (file.fileName() == u".lock"_s) {
            continue;
        }
        const QString target = QDir(to).filePath(file.fileName());
        if (!QFile::copy(file.filePath(), target)) {
            return fail(ErrorCode::Io, i18n("Cannot copy %1 to %2.", file.filePath(), target));
        }
    }
    return {};
}

/// Copies what is not in an image: the TPM, and UEFI variables in a raw file.
Status copyLooseFiles(const VmConfig &config, const QString &vmFolder, const QString &target)
{
    if (config.uefi && !hasQcow2Variables(config)) {
        const QString store = VmStore::resolvePath(vmFolder, config.uefi->variables);
        if (!QFile::copy(store, QDir(target).filePath(QString(VariablesCopy)))) {
            return fail(ErrorCode::Io, i18n("Cannot copy %1.", store));
        }
    }
    // Also for a TPM that was never used, so that a copy that got lost is noticed.
    return config.tpm.enabled ? copyFolder(CommandLine::tpmStateDir(vmFolder), CommandLine::tpmStateDir(target)) : Status{};
}

/// Runs `qemu-img snapshot` on one image.
/// @p refused tells that qemu-img ended by itself with an error, so that it did not stop halfway.
Status changeImage(const QString &option, const QString &id, const Image &image, bool *refused = nullptr)
{
    const Result<QemuImg::ImageArguments> arguments = QemuImg::argumentsFor(image.path, image.format);
    if (!arguments) {
        return fail(arguments.error());
    }
    // This command has no option for the format.
    const QStringList options = arguments->key ? arguments->options : QStringList();
    const Result<ProcessOutput> output = runProcess(Paths::qemuImgBinary(),
                                                    QStringList{u"snapshot"_s, option, tagOf(id)} + options + QStringList{u"--"_s, arguments->image},
                                                    ImageTimeoutMs,
                                                    1024LL * 1024,
                                                    arguments->descriptors());
    if (!output) {
        return fail(output.error());
    }
    if (output->exitCode != 0) {
        if (refused != nullptr) {
            *refused = true;
        }
        return fail(QemuImg::errorOf(i18n("The snapshot in %1 could not be changed.", image.path), output->standardError));
    }
    return {};
}

/// Whether an image has the snapshot. A file that cannot be read has not.
bool hasTag(const Image &image, const QString &id)
{
    const Result<QemuImg::ImageArguments> arguments = QemuImg::argumentsFor(image.path, image.format);
    if (!arguments) {
        return false;
    }
    const Result<ProcessOutput> output =
        runProcess(Paths::qemuImgBinary(),
                   QStringList{u"info"_s, u"-U"_s, u"--output=json"_s} + arguments->options + QStringList{u"--"_s, arguments->image},
                   30000,
                   1024LL * 1024,
                   arguments->descriptors());
    if (!output || output->exitCode != 0) {
        return false;
    }
    const QJsonArray snapshots = QJsonDocument::fromJson(output->standardOutput).object().value("snapshots"_L1).toArray();
    return std::ranges::any_of(snapshots, [&id](const QJsonValue &snapshot) {
        return snapshot.toObject().value("name"_L1).toString() == tagOf(id);
    });
}

Status execute(QmpClient &client, const QString &command, const QJsonObject &arguments = {})
{
    const Result<QJsonValue> reply = client.execute(command, arguments, 30000);
    return reply ? Status{} : Status(fail(reply.error()));
}

/// Runs one of the jobs `snapshot-save`, `snapshot-load` and `snapshot-delete`.
Status runJob(QmpClient &client, const QString &command, QJsonObject arguments)
{
    const QString job = u"plasma-vm-snapshot"_s;
    arguments.insert(u"job-id"_s, job);
    if (const Status started = execute(client, command, arguments); !started) {
        return started;
    }
    const QDeadlineTimer deadline(JobTimeoutMs);
    while (!deadline.hasExpired()) {
        const Result<QJsonValue> reply = client.execute(u"query-jobs"_s, {}, JobTimeoutMs);
        if (!reply) {
            return fail(reply.error());
        }
        const QJsonArray jobs = reply->toArray();
        const auto found = std::ranges::find_if(jobs, [&job](const QJsonValue &entry) {
            return entry.toObject().value("id"_L1).toString() == job;
        });
        if (found == jobs.end()) {
            return fail(ErrorCode::Protocol, i18n("QEMU does not know the result of its work on the snapshot."));
        }
        const QJsonObject object = (*found).toObject();
        if (object.value("status"_L1).toString() == u"concluded"_s) {
            (void)execute(client, u"job-dismiss"_s, {{u"id"_s, job}});
            const QString error = object.value("error"_L1).toString();
            return error.isEmpty() ? Status{} : Status(fail(ErrorCode::Failure, i18n("QEMU could not finish its work on the snapshot."), {error}));
        }
        QThread::msleep(50);
    }
    return fail(ErrorCode::Timeout, i18n("QEMU did not finish its work on the snapshot in time."));
}

QJsonArray nodesOf(const QList<Image> &images)
{
    QJsonArray nodes;
    for (const Image &image : images) {
        nodes.append(image.node);
    }
    return nodes;
}

/// A running or paused VM.
struct Active {
    QString runtimeDir;
    RunningConfig hardware;
    QmpClient client;
};

/// A copy of a VM folder has the same identity, and with that the same unit. Nothing may be done to
/// the VM that runs in the name of another folder.
Status checkOwnRun(const KnownVm &vm, VmState state)
{
    if (state != VmState::Stopped && !VmManager::isRunningFromFolder(vm)) {
        return fail(ErrorCode::WrongState, i18n("Another virtual machine with the same identity is running. Give one of them a new identity first."));
    }
    // What runs is not in the images of the VM (THR-3).
    return state != VmState::Stopped ? Throwaway::checkKept(vm.validConfig()) : Browsing::makeRoom(vm);
}

/// Exists while a snapshot is put back. When it is still there later, the VM is half one thing and
/// half the other (SNAP-8).
QString unfinishedFile(const QString &vmFolder)
{
    return QDir(folder(vmFolder)).filePath(u"unfinished"_s);
}

Result<Active> openActive(const KnownVm &vm)
{
    const Result<QString> runtimeDir = Paths::runtimeDir(vm.validConfig().uuid);
    if (!runtimeDir) {
        return fail(runtimeDir.error());
    }
    Result<QmpClient> client = QmpClient::connectLocked(CommandLine::controlMonitorSocket(*runtimeDir), 10000);
    if (!client) {
        return fail(client.error());
    }
    Result<RunningConfig> hardware = RunningConfig::load(*runtimeDir);
    if (!hardware) {
        return fail(ErrorCode::WrongState, i18n("The virtual machine was started by an older version. Stop it and start it again first."));
    }
    Hotplug::finishRemovals(*client, *hardware, *runtimeDir);
    return Active{*runtimeDir, std::move(*hardware), std::move(*client)};
}

/// Why QEMU cannot save the state of its devices; empty when it can.
QString stateObstacle(QmpClient &client, const VmConfig &config)
{
    if (const QString settings = Hardware::stateObstacle(config); !settings.isEmpty()) {
        return settings;
    }
    const auto isLocked = [](const DiskConfig &disk) {
        return disk.encrypted;
    };
    const auto takesState = [](const DiskConfig &disk) {
        return disk.encrypted && !disk.readOnly;
    };
    if (std::ranges::any_of(config.disks, isLocked) && std::ranges::none_of(config.disks, takesState)) {
        return i18n(
            "The running state has content of the encrypted disk, which is write-protected, and would be readable on another one. Make a snapshot of "
            "the disks only.");
    }
    const Result<QJsonValue> reply = client.execute(u"query-migrate"_s);
    if (!reply) {
        return reply.error().message;
    }
    const QJsonArray reasons = reply->toObject().value("blocked-reasons"_L1).toArray();
    if (reasons.isEmpty()) {
        return {};
    }
    const QString reason = reasons.first().toString();
    if (reason.contains("nvme"_L1)) {
        return i18n("QEMU cannot save the running state of an NVMe disk. A snapshot of the disks only is possible, or another connection for the disk.");
    }
    if (reason.contains("ivshmem"_L1)) {
        return i18n("QEMU cannot save the running state of a VM that shares memory with others. Make a snapshot of the disks only.");
    }
    if (reason.contains("VirtFS"_L1)) {
        return i18n(
            "QEMU cannot save the running state while the guest has a folder mounted that is shared with 9p. Unmount it in the guest first, or share it with "
            "virtiofs.");
    }
    return i18n("QEMU cannot save the running state of this VM: %1", reason);
}

Status saveIndex(const QString &vmFolder, const SnapshotIndex &index)
{
    return writeFileAtomic(indexPath(vmFolder), index.toJson());
}

/// The snapshots of a VM, for one program at a time.
struct Opened {
    FolderLock lock;
    SnapshotIndex index;
};

Result<Opened> open(const QString &vmFolder)
{
    if (!QDir().mkpath(folder(vmFolder))) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1.", folder(vmFolder)));
    }
    Result<FolderLock> lock = FolderLock::acquire(folder(vmFolder), 10000);
    if (!lock) {
        return fail(lock.error());
    }
    Result<SnapshotIndex> index = list(vmFolder);
    if (!index) {
        return fail(index.error());
    }
    return Opened{std::move(*lock), std::move(*index)};
}

/// Stops the guest from writing, through its agent (SNAP-3). Releases it again at the end.
class FrozenGuest
{
public:
    explicit FrozenGuest(const VmConfig &config, const QString &runtimeDir)
    {
        if (!config.agents.qemu) {
            m_problem = i18n(
                "The file systems of the guest were not frozen, because the VM has no channel for the QEMU guest agent. After restoring, the guest starts as "
                "after a power failure.");
            return;
        }
        Result<QemuGuestAgent> agent = QemuGuestAgent::connectTo(CommandLine::guestAgentSocket(runtimeDir));
        if (agent) {
            m_agent = std::move(*agent);
            const Result<QJsonValue> frozen = m_agent->execute(u"guest-fsfreeze-freeze"_s, {}, FreezeTimeoutMs);
            if (frozen) {
                return;
            }
            // Some of them may be frozen all the same.
            (void)m_agent->execute(u"guest-fsfreeze-thaw"_s, {}, FreezeTimeoutMs);
            m_agent.reset();
        }
        m_problem = i18n(
            "The file systems of the guest were not frozen, because its QEMU guest agent did not do so. After restoring, the guest starts as after a power "
            "failure.");
    }

    ~FrozenGuest()
    {
        if (m_agent) {
            (void)m_agent->execute(u"guest-fsfreeze-thaw"_s, {}, FreezeTimeoutMs);
        }
    }
    FrozenGuest(const FrozenGuest &) = delete;
    FrozenGuest &operator=(const FrozenGuest &) = delete;

    [[nodiscard]] QString problem() const
    {
        return m_problem;
    }

private:
    std::optional<QemuGuestAgent> m_agent;
    QString m_problem;
};

/// Writes what makes the snapshot count. When it fails, the images are put back as well (SNAP-4).
using Commit = std::function<Status()>;

/// The part of take() for a VM that runs or is paused.
Status takeActive(Active &active, const QString &vmFolder, const QString &target, Snapshot &snapshot, QStringList &notes, const Commit &commit)
{
    const VmConfig &config = active.hardware.config;
    QmpClient &client = active.client;
    const QList<Image> images = imagesOf(config, vmFolder);
    const QString tag = tagOf(snapshot.id);
    const Result<QJsonValue> status = client.execute(u"query-status"_s);
    if (!status) {
        return fail(status.error());
    }
    const bool running = status->toObject().value("running"_L1).toBool();
    snapshot.wasRunning = running;
    if (snapshot.hasState) {
        const Result<UsbControl::State> usb = UsbControl::State::load(active.runtimeDir);
        if (usb && !usb->devices.isEmpty()) {
            return fail(ErrorCode::WrongState,
                        i18n("The running state cannot be saved while the VM has a USB device of this computer (%1). Take it back first, or make a snapshot of "
                             "the disks only.",
                             usb->devices.constFirst().title));
        }
        if (const QString obstacle = stateObstacle(client, config); !obstacle.isEmpty()) {
            return fail(ErrorCode::WrongState, obstacle);
        }
    }
    // Without a display adapter there is no picture, which is fine.
    (void)execute(client, u"screendump"_s, {{u"filename"_s, QDir(target).filePath(u"screen.png"_s)}, {u"format"_s, u"png"_s}});

    std::optional<FrozenGuest> frozen;
    if (!snapshot.hasState && running) {
        frozen.emplace(config, active.runtimeDir);
        if (!frozen->problem().isEmpty()) {
            notes.append(frozen->problem());
        }
    }
    // Before the guest is stopped: a stop that takes too long happens all the same.
    const auto goOn = qScopeGuard([&client, &notes, running] {
        if (!running) {
            return;
        }
        if (const Status continued = execute(client, u"cont"_s); !continued) {
            notes.append(i18n("The guest is still paused. Resume it. (%1)", continued.error().message));
        }
    });
    if (running) {
        if (const Status stopped = execute(client, u"stop"_s); !stopped) {
            return stopped;
        }
    }
    Status done;
    if (snapshot.hasState) {
        done = runJob(client, u"snapshot-save"_s, {{u"tag"_s, tag}, {u"vmstate"_s, stateNode(images)}, {u"devices"_s, nodesOf(images)}});
    } else {
        QJsonArray actions;
        for (const Image &image : images) {
            actions.append(QJsonObject{{u"type"_s, u"blockdev-snapshot-internal-sync"_s},
                                       {u"data"_s, QJsonObject{{u"device"_s, VmControl::topNodeOf(client, image.node)}, {u"name"_s, tag}}}});
        }
        done = execute(client, u"transaction"_s, {{u"actions"_s, actions}});
    }
    if (done) {
        done = copyLooseFiles(config, vmFolder, target);
    }
    if (done) {
        done = commit();
    }
    if (!done) {
        (void)runJob(client, u"snapshot-delete"_s, {{u"tag"_s, tag}, {u"devices"_s, nodesOf(images)}});
    }
    return done;
}

/// The part of take() for a VM that is off.
Status takeStopped(const VmConfig &config, const QString &vmFolder, const QString &target, const Snapshot &snapshot, const Commit &commit)
{
    if (const Status opens = EncryptedDisks::check(vmFolder, config); !opens) {
        return opens;
    }
    const QList<Image> images = imagesOf(config, vmFolder);
    Status done;
    qsizetype made = 0;
    for (; made < images.size(); ++made) {
        done = changeImage(u"-c"_s, snapshot.id, images.at(made));
        if (!done) {
            break;
        }
    }
    if (done) {
        done = copyLooseFiles(config, vmFolder, target);
    }
    if (done) {
        done = commit();
    }
    if (!done) {
        for (qsizetype i = 0; i < made; ++i) {
            (void)changeImage(u"-d"_s, snapshot.id, images.at(i));
        }
    }
    return done;
}

Result<VmConfig> storedConfig(const QString &vmFolder, const QString &id)
{
    return VmStore::load(snapshotFolder(vmFolder, id));
}

/// What belongs to the VM of now and not to a moment of it (SNAP-6).
VmConfig withPresentIdentity(VmConfig stored, const VmConfig &present)
{
    stored.uuid = present.uuid;
    stored.name = present.name;
    stored.description = present.description;
    stored.lifecycle = present.lifecycle;
    stored.hostShare = present.hostShare;
    stored.revision = present.revision + 1;
    return stored;
}

/// Lets the guest notice that its time was turned back (ADV-10).
void renewGeneration(VmConfig &config, const QUuid &id)
{
    if (config.machine.generationId) {
        config.machine.generationId = id;
    }
}

/// Everything that is needed for restoring has to be there before the first change (SNAP-8).
Status checkComplete(const VmConfig &stored, const QString &vmFolder, const QString &id)
{
    // Without the password it is not possible to see whether an image has the snapshot. One that is not
    // there is told about below.
    VmConfig there = stored;
    there.disks.removeIf([&vmFolder](const DiskConfig &disk) {
        return disk.readOnly || !QFileInfo::exists(VmStore::resolvePath(vmFolder, disk.file));
    });
    if (const Status opens = EncryptedDisks::check(vmFolder, there); !opens) {
        return opens;
    }
    QStringList missing;
    const QString tpm = CommandLine::tpmStateDir(snapshotFolder(vmFolder, id));
    if (stored.tpm.enabled && !QFileInfo(tpm).isDir()) {
        missing.append(i18n("The folder %1 does not exist any more.", tpm));
    }
    const QList<Image> images = imagesOf(stored, vmFolder);
    for (const Image &image : images) {
        if (!QFileInfo::exists(image.path)) {
            missing.append(i18n("The image %1 does not exist any more.", image.path));
        } else if (!hasTag(image, id)) {
            missing.append(i18n("The image %1 does not have this snapshot.", image.path));
        }
    }
    if (stored.uefi && !hasQcow2Variables(stored)) {
        const QString copy = QDir(snapshotFolder(vmFolder, id)).filePath(QString(VariablesCopy));
        if (!QFileInfo::exists(copy)) {
            missing.append(i18n("The file %1 does not exist any more.", copy));
        }
        const QString store = VmStore::resolvePath(vmFolder, stored.uefi->variables);
        if (!VmStore::mayDelete(vmFolder, store) || QFileInfo(store).isSymLink()) {
            missing.append(i18n("The UEFI variables are outside the folder of the virtual machine, in %1.", store));
        }
    }
    if (!missing.isEmpty()) {
        return fail(ErrorCode::NotFound, i18n("The snapshot is not complete. Nothing was changed."), missing);
    }
    return {};
}

/// Puts back the TPM and UEFI variables in a raw file. The new one is complete before the old one goes.
Status restoreLooseFiles(const VmConfig &stored, const QString &vmFolder, const QString &id)
{
    const QDir source(snapshotFolder(vmFolder, id));
    if (stored.uefi && !hasQcow2Variables(stored)) {
        const Result<QByteArray> variables = readFileLimited(source.filePath(QString(VariablesCopy)), Limits::MaxVariablesBytes);
        if (!variables) {
            return fail(variables.error());
        }
        if (const Status written = writeFileAtomic(VmStore::resolvePath(vmFolder, stored.uefi->variables), *variables); !written) {
            return written;
        }
    }
    if (!stored.tpm.enabled) {
        return {};
    }
    const QString present = CommandLine::tpmStateDir(vmFolder);
    const QString saved = CommandLine::tpmStateDir(source.path());
    const QString next = present + u".new"_s;
    const QString old = present + u".old"_s;
    removeFolder(next);
    if (const Status copied = copyFolder(saved, next); !copied) {
        removeFolder(next);
        return copied;
    }
    const bool hadOne = QFileInfo::exists(present);
    if (hadOne) {
        removeFolder(old);
        if (!QDir().rename(present, old)) {
            return fail(ErrorCode::Io, i18n("Cannot rename %1.", present));
        }
    }
    if (!QDir().rename(next, present)) {
        if (hadOne) {
            QDir().rename(old, present);
        }
        return fail(ErrorCode::Io, i18n("Cannot put back the TPM. Its copy is in %1.", next));
    }
    removeFolder(old);
    return {};
}

/// Loads the running state and lets the guest go on (SNAP-7).
Status loadState(QmpClient &client, const VmConfig &config, const Snapshot &snapshot, const QString &vmFolder, const QString &runtimeDir)
{
    const QList<Image> images = imagesOf(config, vmFolder);
    const Status loaded =
        runJob(client, u"snapshot-load"_s, {{u"tag"_s, tagOf(snapshot.id)}, {u"vmstate"_s, stateNode(images)}, {u"devices"_s, nodesOf(images)}});
    if (!loaded) {
        return fail(ErrorCode::Failure,
                    i18n("The running state could not be loaded. The disks were restored: the VM can be started from them."),
                    {loaded.error().fullText()});
    }
    if (!snapshot.wasRunning) {
        VmControl::markPaused(runtimeDir);
        return {};
    }
    return execute(client, u"cont"_s);
}

/// The hardware of a running state as settings of the VM, which can have another number since then.
VmConfig asPresent(VmConfig config, const QUuid &uuid)
{
    config.uuid = uuid;
    return config;
}

/// The settings that belong to the running state of a snapshot, or nothing for one without.
Result<std::optional<VmConfig>> stateConfig(const KnownVm &vm, const QString &id)
{
    if (!vm.config) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration of this virtual machine cannot be read."));
    }
    const Result<Opened> opened = open(vm.folder);
    if (!opened) {
        return fail(opened.error());
    }
    const Snapshot *snapshot = opened->index.find(id);
    if (snapshot == nullptr) {
        return fail(ErrorCode::NotFound, i18n("The snapshot does not exist any more."));
    }
    if (!snapshot->hasState) {
        return std::nullopt;
    }
    const Result<RunningConfig> hardware = RunningConfig::load(snapshotFolder(vm.folder, id));
    if (!hardware) {
        return fail(hardware.error());
    }
    return asPresent(hardware->config, vm.config->uuid);
}

} // namespace

QString folder(const QString &vmFolder)
{
    return QDir(vmFolder).filePath(QString(VmStore::SnapshotsDirName));
}

QString indexPath(const QString &vmFolder)
{
    return QDir(folder(vmFolder)).filePath(u"index.json"_s);
}

QString pictureFile(const QString &vmFolder, const QString &id)
{
    return QDir(snapshotFolder(vmFolder, id)).filePath(u"screen.png"_s);
}

QString tagOf(const QString &id)
{
    return u"pvm-"_s + id;
}

Result<SnapshotIndex> list(const QString &vmFolder)
{
    const QString path = indexPath(vmFolder);
    if (!QFileInfo::exists(path)) {
        return SnapshotIndex{};
    }
    const Result<QByteArray> data = readFileLimited(path, SnapshotIndex::MaxBytes);
    if (!data) {
        return fail(data.error());
    }
    return SnapshotIndex::fromJson(*data);
}

Ability ability(const KnownVm &vm)
{
    Ability result;
    if (!vm.config) {
        result.obstacle = i18n("The configuration of this virtual machine cannot be read.");
        return result;
    }
    const VmState state = VmControl::state(*vm.config).value_or(VmState::Stopped);
    result.active = state == VmState::Running || state == VmState::Paused;
    if (state == VmState::Starting || state == VmState::Stopping) {
        result.obstacle = i18n("The virtual machine is starting or stopping.");
        return result;
    }
    if (const Status own = checkOwnRun(vm, state); !own) {
        result.obstacle = own.error().message;
        return result;
    }
    if (!result.active) {
        result.obstacle = diskObstacle(*vm.config);
        result.stateObstacle = i18n("The virtual machine is off.");
        return result;
    }
    Result<Active> active = openActive(vm);
    if (!active) {
        result.obstacle = active.error().message;
        return result;
    }
    result.obstacle = diskObstacle(active->hardware.config);
    result.stateObstacle = stateObstacle(active->client, active->hardware.config);
    return result;
}

Result<Outcome> take(const KnownVm &vm, const Request &request)
{
    if (!vm.config) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration of this virtual machine cannot be read."));
    }
    Result<Opened> opened = open(vm.folder);
    if (!opened) {
        return fail(opened.error());
    }
    SnapshotIndex &index = opened->index;
    if (const Status name = index.checkName(request.name); !name) {
        return fail(name.error());
    }
    if (index.snapshots.size() >= SnapshotIndex::MaxSnapshots) {
        return fail(ErrorCode::Usage, i18n("A virtual machine can have at most %1 snapshots.", SnapshotIndex::MaxSnapshots));
    }
    if (const Status description = SnapshotIndex::checkDescription(request.description); !description) {
        return fail(description.error());
    }
    if (const Status whole = checkFinished(vm.folder); !whole) {
        return fail(whole.error());
    }
    if (const Status usual = Templates::checkNoTemplate(*vm.config); !usual) {
        return fail(usual.error());
    }
    if (const Status installed = UnattendedInstall::checkReady(vm.folder, vm.config->name); !installed) {
        return fail(installed.error());
    }
    if (const Status taken = FirstStart::checkTaken(vm.folder, vm.config->name); !taken) {
        return fail(taken.error());
    }
    const Result<VmState> state = VmControl::state(*vm.config);
    if (!state) {
        return fail(state.error());
    }
    if (const Status own = checkOwnRun(vm, *state); !own) {
        return fail(own.error());
    }
    const bool active = *state == VmState::Running || *state == VmState::Paused;
    if (!active && *state != VmState::Stopped) {
        return fail(ErrorCode::WrongState, i18n("The virtual machine is starting or stopping."));
    }
    if (!active && request.withState) {
        return fail(ErrorCode::WrongState, i18n("The virtual machine is off, so there is no running state to keep."));
    }

    Outcome outcome;
    Snapshot &snapshot = outcome.snapshot;
    snapshot.id = index.newId();
    snapshot.name = request.name;
    snapshot.description = request.description;
    snapshot.created = QDateTime::fromSecsSinceEpoch(QDateTime::currentSecsSinceEpoch(), QTimeZone::UTC);
    snapshot.hasState = request.withState;
    snapshot.automatic = request.automatic;

    const QString target = snapshotFolder(vm.folder, snapshot.id);
    if (!QDir().mkpath(target)) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1.", target));
    }
    auto rollBack = qScopeGuard([&target] {
        QDir(target).removeRecursively();
    });

    RunningConfig hardware{*vm.config, {}, Hardware::needsSharedMemory(*vm.config)};
    const Commit commit = [&]() -> Status {
        if (snapshot.hasState) {
            if (const Status saved = hardware.save(target); !saved) {
                return saved;
            }
        }
        if (const Status saved = writeFileAtomic(VmStore::configPath(target), hardware.config.toJson()); !saved) {
            return saved;
        }
        index.append(snapshot);
        return saveIndex(vm.folder, index);
    };
    if (active) {
        Result<Active> running = openActive(vm);
        if (!running) {
            return fail(running.error());
        }
        hardware = running->hardware;
        if (const QString obstacle = diskObstacle(hardware.config); !obstacle.isEmpty()) {
            return fail(ErrorCode::WrongState, obstacle);
        }
        if (const Status taken = takeActive(*running, vm.folder, target, snapshot, outcome.notes, commit); !taken) {
            // The notes say, for example, that the guest is still paused.
            Error error = taken.error();
            error.details += outcome.notes;
            return fail(error);
        }
    } else {
        // Nobody can start the VM meanwhile.
        const Result<FolderLock> lock = FolderLock::acquire(vm.folder, 10000);
        if (!lock) {
            return fail(lock.error());
        }
        if (VmManager::isRunningFromFolder(vm)) {
            return fail(ErrorCode::WrongState, i18n("The virtual machine is starting or stopping."));
        }
        // The caller may know an older version of the settings.
        const Result<VmConfig> present = VmStore::load(vm.folder);
        if (!present) {
            return fail(present.error());
        }
        hardware.config = *present;
        if (const QString obstacle = diskObstacle(hardware.config); !obstacle.isEmpty()) {
            return fail(ErrorCode::WrongState, obstacle);
        }
        if (const Status taken = takeStopped(hardware.config, vm.folder, target, snapshot, commit); !taken) {
            return fail(taken.error());
        }
    }
    rollBack.dismiss();
    snapshot = index.snapshots.constLast();
    return outcome;
}

Result<QStringList> openThings(const KnownVm &vm, const QString &id)
{
    const Result<std::optional<VmConfig>> config = stateConfig(vm, id);
    if (!config) {
        return fail(config.error());
    }
    return *config ? LocalAccess::open(vm.folder, **config) : QStringList();
}

Status agree(const KnownVm &vm, const QString &id)
{
    const Result<std::optional<VmConfig>> config = stateConfig(vm, id);
    if (!config) {
        return fail(config.error());
    }
    return *config ? LocalAccess::agree(vm.folder, **config) : Status{};
}

Result<Outcome> restore(const KnownVm &vm, const QList<KnownVm> &all, const QString &id, const RestoreOptions &options)
{
    if (!vm.config) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration of this virtual machine cannot be read."));
    }
    Result<Opened> opened = open(vm.folder);
    if (!opened) {
        return fail(opened.error());
    }
    if (const Status usual = Templates::checkNoTemplate(*vm.config); !usual) {
        return fail(usual.error());
    }
    const Snapshot *found = opened->index.find(id);
    if (found == nullptr) {
        return fail(ErrorCode::NotFound, i18n("The snapshot does not exist any more."));
    }
    Outcome outcome{*found, {}};
    const Snapshot &snapshot = outcome.snapshot;
    const Result<VmConfig> stored = storedConfig(vm.folder, id);
    if (!stored) {
        return fail(stored.error());
    }
    if (const Status complete = checkComplete(*stored, vm.folder, id); !complete) {
        return fail(complete.error());
    }
    const bool useState = snapshot.hasState && options.useState;
    std::optional<RunningConfig> hardware;
    if (useState) {
        const Result<RunningConfig> loaded = RunningConfig::load(snapshotFolder(vm.folder, id));
        if (!loaded) {
            return fail(loaded.error());
        }
        hardware = *loaded;
        if (const QStringList things = LocalAccess::open(vm.folder, asPresent(hardware->config, vm.config->uuid)); !things.isEmpty()) {
            return fail(ErrorCode::WrongState,
                        i18n("The running state in this snapshot uses things of this computer that nobody agreed to here. Restore it in the application or "
                             "with \"plasma-vm snapshot restore\" and agree, or restore only the disks."),
                        things);
        }
    }
    const Result<VmState> state = VmControl::state(*vm.config);
    if (!state) {
        return fail(state.error());
    }
    if (const Status own = checkOwnRun(vm, *state); !own) {
        return fail(own.error());
    }
    // An image can have moved to another VM since then. What that one wrote must stay.
    const QStringList others = VmManager::imagesOfOthers(vm.folder, all);
    const QList<Image> covered = imagesOf(*stored, vm.folder);
    for (const Image &image : covered) {
        if (others.contains(QFileInfo(image.path).canonicalFilePath())) {
            return fail(ErrorCode::WrongState,
                        i18n("Another virtual machine uses the image %1 now, so it cannot go back to this snapshot. Nothing was changed.", image.path));
        }
    }
    if (*state != VmState::Stopped) {
        if (!options.turnOff) {
            return fail(ErrorCode::WrongState, i18n("%1 is running. Stop it first.", vm.config->name));
        }
        if (const Status stopped = VmControl::stop(vm, true); !stopped) {
            return fail(stopped.error());
        }
    }

    KnownVm restored = vm;
    const QUuid generation = QUuid::createUuid();
    {
        const Result<FolderLock> lock = FolderLock::acquire(vm.folder, 10000);
        if (!lock) {
            return fail(lock.error());
        }
        const Result<VmConfig> present = VmStore::load(vm.folder);
        if (!present) {
            return fail(present.error());
        }
        if (VmManager::isRunningFromFolder(vm)) {
            return fail(ErrorCode::WrongState, i18n("%1 is running. Stop it first.", vm.config->name));
        }
        const bool wasWhole = !QFileInfo::exists(unfinishedFile(vm.folder));
        if (const Status marked = writeFileAtomic(unfinishedFile(vm.folder), id.toUtf8()); !marked) {
            return fail(marked.error());
        }
        const auto broken = [&](const Error &error) {
            return fail(error.code, i18n("The snapshot was restored only in part. Restore it again, or restore another one."), {error.fullText()});
        };
        for (qsizetype i = 0; i < covered.size(); ++i) {
            bool refused = false;
            if (const Status applied = changeImage(u"-a"_s, id, covered.at(i), &refused); !applied) {
                if (i == 0 && wasWhole && refused) {
                    // Nothing was changed yet.
                    QFile::remove(unfinishedFile(vm.folder));
                    return fail(applied.error());
                }
                return broken(applied.error());
            }
        }
        if (const Status copied = restoreLooseFiles(*stored, vm.folder, id); !copied) {
            return broken(copied.error());
        }
        restored.config = withPresentIdentity(*stored, *present);
        renewGeneration(*restored.config, generation);
        if (const Status saved = writeFileAtomic(VmStore::configPath(vm.folder), restored.config->toJson()); !saved) {
            return broken(saved.error());
        }
        opened->index.current = id;
        if (const Status saved = saveIndex(vm.folder, opened->index); !saved) {
            return broken(saved.error());
        }
        QFile::remove(unfinishedFile(vm.folder));
    }
    if (!hardware) {
        return outcome;
    }

    hardware->config = withPresentIdentity(hardware->config, *restored.config);
    hardware->config.revision = restored.config->revision;
    renewGeneration(hardware->config, generation);
    restored.config = hardware->config;
    const Result<QString> runtimeDir = Paths::runtimeDir(restored.config->uuid);
    if (!runtimeDir) {
        return fail(runtimeDir.error());
    }
    VmControl::SavedState saved;
    saved.modules = hardware->modules;
    saved.load = [&](QmpClient &client) {
        return loadState(client, hardware->config, snapshot, vm.folder, *runtimeDir);
    };
    if (const Status started = VmControl::start(restored, all, saved); !started) {
        return fail(started.error());
    }
    // The clock of the guest stood still since the snapshot. Without an agent the guest finds the
    // time itself, from the network.
    if (snapshot.wasRunning && restored.config->agents.qemu) {
        if (Result<QemuGuestAgent> agent = QemuGuestAgent::connectTo(CommandLine::guestAgentSocket(*runtimeDir))) {
            const qint64 now = QDateTime::currentMSecsSinceEpoch() * 1000000;
            (void)agent->execute(u"guest-set-time"_s, {{u"time"_s, now}}, 10000);
        }
    }
    return outcome;
}

Result<Outcome> remove(const KnownVm &vm, const QString &id)
{
    Result<Opened> opened = open(vm.folder);
    if (!opened) {
        return fail(opened.error());
    }
    const Snapshot *found = opened->index.find(id);
    if (found == nullptr) {
        return fail(ErrorCode::NotFound, i18n("The snapshot does not exist any more."));
    }
    if (const Status whole = checkFinished(vm.folder); !whole) {
        return fail(whole.error());
    }
    Outcome outcome{*found, {}};
    // What a running QEMU has open can only be changed by it. A VM that is off cannot be started
    // meanwhile.
    std::optional<Active> active;
    std::optional<FolderLock> stopped;
    if (!vm.config || !VmManager::isRunningFromFolder(vm)) {
        Result<FolderLock> lock = FolderLock::acquire(vm.folder, 10000);
        if (!lock) {
            return fail(lock.error());
        }
        stopped.emplace(std::move(*lock));
    }
    const bool runs = vm.config && VmManager::isRunningFromFolder(vm);
    if (const Status room = runs || !vm.config ? Status() : Browsing::makeRoom(vm); !room) {
        return fail(room.error());
    }
    if (const Status kept = runs ? Throwaway::checkKept(*vm.config) : Status(); !kept) {
        return fail(kept.error());
    }
    const Result<VmConfig> stored = storedConfig(vm.folder, id);
    if (stored) {
        // What QEMU does not have open now needs the password. Before anything is removed, and before the
        // connection with QEMU: a shutdown would have to wait for the user.
        VmConfig open;
        if (runs) {
            const Result<QString> runtimeDir = Paths::runtimeDir(vm.validConfig().uuid);
            const Result<RunningConfig> hardware = runtimeDir ? RunningConfig::load(*runtimeDir) : fail(runtimeDir.error());
            open = hardware ? hardware->config : VmConfig{};
        }
        VmConfig rest = *stored;
        rest.disks.removeIf([&](const DiskConfig &disk) {
            return disk.readOnly || std::ranges::contains(open.disks, disk.file, &DiskConfig::file)
                || !QFileInfo::exists(VmStore::resolvePath(vm.folder, disk.file));
        });
        if (const Status opens = EncryptedDisks::check(vm.folder, rest); !opens) {
            return fail(opens.error());
        }
    }
    if (runs) {
        stopped.reset();
        Result<Active> running = openActive(vm);
        if (!running) {
            return fail(running.error());
        }
        active.emplace(std::move(*running));
    }
    opened->index.remove(id);
    if (const Status saved = saveIndex(vm.folder, opened->index); !saved) {
        return fail(saved.error());
    }

    if (stored) {
        const QList<Image> inUse = active ? imagesOf(active->hardware.config, vm.folder) : QList<Image>();
        QList<Image> online;
        const QList<Image> images = imagesOf(*stored, vm.folder);
        for (const Image &image : images) {
            const auto open = std::ranges::find(inUse, image.path, &Image::path);
            if (open != inUse.end()) {
                online.append(*open);
            } else if (QFileInfo::exists(image.path) && hasTag(image, id)) {
                if (const Status deleted = changeImage(u"-d"_s, id, image); !deleted) {
                    outcome.notes.append(deleted.error().fullText());
                }
            }
        }
        if (active && !online.isEmpty()) {
            if (const Status deleted = runJob(active->client, u"snapshot-delete"_s, {{u"tag"_s, tagOf(id)}, {u"devices"_s, nodesOf(online)}}); !deleted) {
                outcome.notes.append(deleted.error().fullText());
            }
        }
    } else {
        outcome.notes.append(i18n("The settings of the snapshot cannot be read, so its data stays in the images."));
    }
    removeFolder(snapshotFolder(vm.folder, id));
    return outcome;
}

Status checkFinished(const QString &vmFolder)
{
    const QString marker = unfinishedFile(vmFolder);
    if (!QFileInfo::exists(marker)) {
        return {};
    }
    return fail(
        ErrorCode::WrongState,
        i18n("Restoring a snapshot was interrupted, so the disks and settings of this virtual machine do not belong together. Restore a snapshot first."),
        {i18n("To use it as it is all the same, delete the file %1.", marker)});
}

Status edit(const QString &vmFolder, const QString &id, const QString &name, const QString &description)
{
    Result<Opened> opened = open(vmFolder);
    if (!opened) {
        return fail(opened.error());
    }
    const auto found = std::ranges::find(opened->index.snapshots, id, &Snapshot::id);
    if (found == opened->index.snapshots.end()) {
        return fail(ErrorCode::NotFound, i18n("The snapshot does not exist any more."));
    }
    if (const Status usable = opened->index.checkName(name, id); !usable) {
        return usable;
    }
    if (const Status usable = SnapshotIndex::checkDescription(description); !usable) {
        return usable;
    }
    // What the user gave a name or a text of its own is theirs from now on (ASN-2).
    found->automatic = found->automatic && found->name == name && found->description == description;
    found->name = name;
    found->description = description;
    return saveIndex(vmFolder, opened->index);
}

Result<QStringList> images(const QString &vmFolder)
{
    const Result<SnapshotIndex> index = list(vmFolder);
    if (!index) {
        return fail(index.error());
    }
    QStringList paths;
    for (const Snapshot &snapshot : index->snapshots) {
        const Result<VmConfig> stored = storedConfig(vmFolder, snapshot.id);
        if (!stored) {
            return fail(stored.error());
        }
        const QList<Image> images = imagesOf(*stored, vmFolder);
        for (const Image &image : images) {
            if (!paths.contains(image.path)) {
                paths.append(image.path);
            }
        }
    }
    return paths;
}

Result<QStringList> encryptedImages(const QString &vmFolder)
{
    const Result<SnapshotIndex> index = list(vmFolder);
    if (!index) {
        return fail(index.error());
    }
    QStringList paths;
    for (const Snapshot &snapshot : index->snapshots) {
        const Result<VmConfig> stored = storedConfig(vmFolder, snapshot.id);
        if (!stored) {
            return fail(stored.error());
        }
        for (const DiskConfig &disk : stored->disks) {
            if (disk.encrypted) {
                paths.append(VmStore::resolvePath(vmFolder, disk.file));
            }
        }
    }
    paths.removeDuplicates();
    return paths;
}

Status checkUnused(const QString &vmFolder, const QString &imagePath)
{
    const Result<QStringList> used = images(vmFolder);
    if (!used) {
        return fail(used.error());
    }
    if (used->contains(QDir::cleanPath(imagePath))) {
        return fail(ErrorCode::WrongState, i18n("A snapshot of the virtual machine needs the image %1. Delete the snapshots first.", imagePath));
    }
    return {};
}

} // namespace PlasmaVm::Snapshots
