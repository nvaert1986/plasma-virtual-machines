// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/hotplug.h"

#include "config/hardware.h"
#include "config/vmstore.h"
#include "host/bridgeattach.h"
#include "lifecycle/capture.h"
#include "lifecycle/launchplan.h"
#include "lifecycle/systemd.h"
#include "lifecycle/throwaway.h"
#include "lifecycle/usbcontrol.h"
#include "lifecycle/vmcontrol.h"
#include "manage/encrypteddisks.h"
#include "qemu/plugcommands.h"
#include "qmp/qmpclient.h"
#include "registry/localaccess.h"
#include "storage/diskkey.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QScopeGuard>
#include <QSet>
#include <QStandardPaths>
#include <QThread>

#include <algorithm>
#include <array>
#include <fcntl.h>
#include <ranges>
#include <unistd.h>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Hotplug
{

namespace
{

/// A guest that wants to release a device does so within a few seconds.
constexpr int ReleaseTimeoutMs = 20000;
/// A slot of PCI Express takes five seconds before it acts on a question.
constexpr int AskAgainMs = 6500;
constexpr int HelperTimeoutMs = 15000;

/// The place of a device exists in the running VM and nothing is in it.
bool isPlaceFree(const RunningConfig &running, const VmConfig &wanted, const PciAddress &address)
{
    const VmConfig &present = running.config;
    if (std::ranges::any_of(Hardware::usedAddresses(present), [&address](const Hardware::UsedAddress &used) {
            return used.address == address;
        })) {
        return false;
    }
    if (present.machine.chipset == Chipset::I440fx) {
        return true;
    }
    const auto port = std::ranges::find(present.machine.pciPorts, address.bus, &PciPort::id);
    return port != present.machine.pciPorts.end() && std::ranges::contains(wanted.machine.pciPorts, *port);
}

bool canPlug(DiskBus bus)
{
    return bus == DiskBus::VirtioBlk || bus == DiskBus::VirtioScsi || bus == DiskBus::Nvme || bus == DiskBus::Usb;
}

/// Older PCI cards on Q35 are behind a bridge that most guests cannot change while they run.
bool canPlug(Chipset chipset, NicModel model)
{
    const Hardware::Place place = Hardware::placeOf(model);
    return place == Hardware::Place::Express || (place == Hardware::Place::Conventional && chipset == Chipset::I440fx);
}

/// Only what the guest sees of a disk; the boot order is no part of it.
DiskConfig withoutOrder(DiskConfig disk)
{
    disk.bootIndex.reset();
    return disk;
}

QString diskText(const DiskConfig &disk)
{
    return i18n("disk %1 (%2)", disk.id, QFileInfo(disk.file).fileName());
}

QString nicText(const NicConfig &nic)
{
    return i18n("network card %1", nic.id);
}

bool isBootDisk(const VmConfig &config, const DiskConfig &disk)
{
    if (!disk.bootIndex) {
        return false;
    }
    return std::ranges::none_of(config.disks, [&disk](const DiskConfig &other) {
        return other.bootIndex && *other.bootIndex < *disk.bootIndex;
    });
}

void planDisks(const RunningConfig &running, const VmConfig &wanted, Plan &plan)
{
    // Places that the steps before make free count as free.
    RunningConfig after = running;
    for (const DiskConfig &disk : running.config.disks) {
        const auto next = std::ranges::find(wanted.disks, disk.id, &DiskConfig::id);
        if (next != wanted.disks.end() && withoutOrder(*next) == withoutOrder(disk)) {
            continue;
        }
        if (next != wanted.disks.end()) {
            // The guest notices nothing of it.
            DiskConfig same = withoutOrder(disk);
            same.limits = next->limits;
            if (same == withoutOrder(*next)) {
                plan.steps.append({Step::Kind::SetLimits, disk.id});
                continue;
            }
        }
        if (next != wanted.disks.end() && next->file == disk.file) {
            plan.waiting.append(i18n("The new options of %1 count from the next start.", diskText(disk)));
        } else if (!canPlug(disk.bus)) {
            plan.waiting.append(
                i18n("%1 goes away at the next start: disks with %2 cannot be removed while the VM runs.", diskText(disk), Hardware::label(disk.bus)));
        } else if (isBootDisk(running.config, disk)) {
            plan.waiting.append(i18n("%1 goes away at the next start: the guest was started from it.", diskText(disk)));
        } else {
            plan.steps.append({Step::Kind::RemoveDisk, disk.id});
            after.config.disks.removeIf([&disk](const DiskConfig &other) {
                return other.id == disk.id;
            });
        }
    }
    // The controller stays without disks until the VM is off. Linux can hang when it goes right after its
    // last disk, and then the watchdog resets the guest.
    for (const DiskConfig &disk : wanted.disks) {
        if (std::ranges::contains(after.config.disks, disk.id, &DiskConfig::id)) {
            continue;
        }
        if (!canPlug(disk.bus)) {
            plan.waiting.append(
                i18n("%1 comes at the next start: disks with %2 cannot be added while the VM runs.", diskText(disk), Hardware::label(disk.bus)));
            continue;
        }
        bool possible = false;
        if (disk.physical) {
            plan.waiting.append(i18n("%1 comes at the next start: only then the password for a physical disk is asked.", diskText(disk)));
            continue;
        }
        if (disk.bus == DiskBus::Usb) {
            const InputConfig &input = running.config.input;
            const bool sameController = Hardware::hasUsbController(running.config) && input.usbController == wanted.input.usbController;
            possible = sameController && disk.unit <= Hardware::usbPorts(input) && std::ranges::none_of(after.config.disks, [&disk](const DiskConfig &other) {
                           return other.bus == DiskBus::Usb && other.unit == disk.unit;
                       });
        } else if (disk.bus != DiskBus::VirtioScsi) {
            possible = isPlaceFree(after, wanted, disk.pci);
        } else if (after.config.scsiController) {
            possible = after.config.scsiController == wanted.scsiController && std::ranges::none_of(after.config.disks, [&disk](const DiskConfig &other) {
                           return other.bus == DiskBus::VirtioScsi && other.unit == disk.unit;
                       });
        } else {
            possible = wanted.scsiController && isPlaceFree(after, wanted, *wanted.scsiController);
            if (possible) {
                plan.steps.append({Step::Kind::AddController, {}});
                after.config.scsiController = wanted.scsiController;
            }
        }
        if (possible) {
            plan.steps.append({Step::Kind::AddDisk, disk.id});
            after.config.disks.append(disk);
        } else {
            plan.waiting.append(i18n("%1 comes at the next start: its place is not free in the running VM.", diskText(disk)));
        }
    }
}

void planNics(const RunningConfig &running, const VmConfig &wanted, Plan &plan)
{
    const Chipset chipset = running.config.machine.chipset;
    RunningConfig after = running;
    QList<Step> cables;
    for (const NicConfig &nic : running.config.nics) {
        const auto next = std::ranges::find(wanted.nics, nic.id, &NicConfig::id);
        const bool stays = next != wanted.nics.end();
        if (stays) {
            // These two change without the guest losing its card.
            NicConfig same = nic;
            same.cable = next->cable;
            same.port = next->port;
            same.vhost = next->vhost;
            if (same == *next) {
                if (nic.vhost != next->vhost) {
                    plan.waiting.append(i18n("How the traffic of %1 is moved changes at the next start.", nicText(nic)));
                }
                if (nic.port != next->port) {
                    cables.append({Step::Kind::SetPort, nic.id});
                }
                if (nic.cable != next->cable) {
                    cables.append({Step::Kind::SetCable, nic.id});
                }
                continue;
            }
        }
        if (!canPlug(chipset, nic.model)) {
            plan.waiting.append(i18n("The change of %1 counts from the next start: a card of this kind cannot be changed while the VM runs.", nicText(nic)));
            continue;
        }
        if (stays && (next->model != nic.model || next->pci != nic.pci)) {
            plan.waiting.append(i18n("The new kind or place of %1 counts from the next start.", nicText(nic)));
            continue;
        }
        plan.steps.append({Step::Kind::RemoveNic, nic.id});
        after.config.nics.removeIf([&nic](const NicConfig &other) {
            return other.id == nic.id;
        });
    }
    for (const NicConfig &nic : wanted.nics) {
        if (std::ranges::contains(after.config.nics, nic.id, &NicConfig::id)) {
            continue;
        }
        if (!canPlug(chipset, nic.model)) {
            plan.waiting.append(i18n("%1 comes at the next start: a card of this kind cannot be added while the VM runs.", nicText(nic)));
        } else if (!isPlaceFree(after, wanted, nic.pci)) {
            plan.waiting.append(i18n("%1 comes at the next start: its place is not free in the running VM.", nicText(nic)));
        } else {
            plan.steps.append({Step::Kind::AddNic, nic.id});
            after.config.nics.append(nic);
        }
    }
    plan.steps.append(cables);
}

void planProcessors(const RunningConfig &running, const VmConfig &wanted, Plan &plan)
{
    CpuConfig sameNumber = running.config.cpu;
    sameNumber.inUse = wanted.cpu.inUse;
    if (running.config.cpu == wanted.cpu) {
        return;
    }
    if (sameNumber == wanted.cpu && running.config.cpu.inUse != 0 && wanted.cpu.inUse != 0) {
        plan.steps.append({Step::Kind::SetProcessors, {}});
    } else {
        plan.waiting.append(i18n("The change of the processors counts from the next start."));
    }
}

void planMemory(const RunningConfig &running, const VmConfig &wanted, Plan &plan)
{
    const MemoryConfig &present = running.config.memory;
    if (present.sizeMiB == wanted.memory.sizeMiB) {
        return;
    }
    const qint64 more = wanted.memory.sizeMiB - present.sizeMiB;
    if (present.maximumMiB == 0) {
        plan.waiting.append(i18n("The new size of the memory counts from the next start."));
    } else if (more < 0) {
        plan.waiting.append(i18n("Less memory counts from the next start."));
    } else if (wanted.memory.sizeMiB > present.maximumMiB) {
        plan.waiting.append(i18n("More memory than the maximum of the running VM counts from the next start."));
    } else if (more % Limits::MemoryStepMiB != 0) {
        plan.waiting.append(i18n("Memory can only be added in steps of %1 MiB while the VM runs.", Limits::MemoryStepMiB));
    } else if (running.modules.size() + modulesFor(running, wanted.memory.sizeMiB).size() > Limits::MemorySlots) {
        plan.waiting.append(i18n("The VM has no place for more memory until its next start."));
    } else {
        plan.steps.append({Step::Kind::AddMemory, {}});
    }
}

QString folderText(const SharedFolderConfig &folder)
{
    return i18n("the shared folder %1", folder.name);
}

/// SHR-9.
void planFolders(const RunningConfig &running, const VmConfig &wanted, Plan &plan)
{
    RunningConfig after = running;
    for (const SharedFolderConfig &folder : running.config.sharedFolders) {
        if (wanted.sharedFolders.contains(folder)) {
            continue;
        }
        if (folder.way != ShareWay::Virtiofs) {
            plan.waiting.append(i18n("The change of %1 counts from the next start: 9p cannot change while the VM runs.", folderText(folder)));
            continue;
        }
        plan.steps.append({Step::Kind::RemoveFolder, folder.id});
        after.config.sharedFolders.removeOne(folder);
    }
    for (const SharedFolderConfig &folder : wanted.sharedFolders) {
        if (std::ranges::contains(after.config.sharedFolders, folder.id, &SharedFolderConfig::id)) {
            continue;
        }
        if (folder.way != ShareWay::Virtiofs) {
            plan.waiting.append(i18n("%1 comes at the next start: 9p cannot be added while the VM runs.", folderText(folder)));
        } else if (!running.sharedMemory) {
            plan.waiting.append(
                i18n("%1 comes at the next start: the VM was started without shared folders, and needs other memory for them.", folderText(folder)));
        } else if (!isPlaceFree(after, wanted, folder.pci)) {
            plan.waiting.append(i18n("%1 comes at the next start: its place is not free in the running VM.", folderText(folder)));
        } else {
            plan.steps.append({Step::Kind::AddFolder, folder.id});
            after.config.sharedFolders.append(folder);
        }
    }
}

Status runCommand(QmpClient &client, const QString &command, const QJsonObject &arguments)
{
    const Result<QJsonValue> reply = client.execute(command, arguments);
    return reply ? Status{} : Status(fail(reply.error()));
}

/// Orders the devices of the running VM as in the wanted configuration, so that both give the same
/// command line when they have the same devices.
template<typename Item>
void orderAs(QList<Item> &items, const QList<Item> &wanted)
{
    std::ranges::stable_sort(items, {}, [&wanted](const Item &item) {
        const auto position = std::ranges::find(wanted, item.id, &Item::id);
        return std::distance(wanted.begin(), position);
    });
}

/// Makes QEMU close the image of a disk whose device is gone.
Status closeImage(QmpClient &client, const DiskConfig &disk, const QString &runtimeDir)
{
    const auto isGone = [](const Status &status) {
        return status || status.error().fullText().contains("Failed to find node"_L1);
    };
    // QEMU finishes the last requests of the device first.
    Status closed;
    const QString limit = disk.id + u"-limit"_s;
    for (int attempt = 0; attempt < 20; ++attempt) {
        closed = runCommand(client, u"blockdev-del"_s, {{u"node-name"_s, limit}});
        if (isGone(closed)) {
            closed = runCommand(client, u"blockdev-del"_s, {{u"node-name"_s, disk.id}});
        }
        if (isGone(closed)) {
            break;
        }
        QThread::msleep(100);
    }
    if (!isGone(closed)) {
        return closed;
    }
    (void)runCommand(client, u"object-del"_s, {{u"id"_s, CommandLine::limitsObject(disk.id)}});
    if (disk.encrypted) {
        (void)runCommand(client, u"blockdev-del"_s, {{u"node-name"_s, QString(disk.id + u"-luks"_s)}});
    }
    (void)runCommand(client, u"blockdev-del"_s, {{u"node-name"_s, QString(disk.id + u"-file"_s)}});
    if (disk.ioThread && disk.bus == DiskBus::VirtioBlk) {
        (void)runCommand(client, u"object-del"_s, {{u"id"_s, QString(disk.id + u"-thread"_s)}});
    }
    if (disk.physical) {
        // QEMU keeps the file it was started with, and with it this computer cannot use the disk.
        const Result<LaunchPlan> plan = LaunchPlan::load(runtimeDir);
        const QList<PhysicalDiskFile> files = plan ? plan->physicalDisks : QList<PhysicalDiskFile>();
        if (const auto file = std::ranges::find(files, disk.id, &PhysicalDiskFile::diskId); file != files.end()) {
            return runCommand(client, u"remove-fd"_s, {{u"fdset-id"_s, file->fd}});
        }
    }
    return {};
}

/// Ends what served a folder whose device is gone. The program itself stops with the connection.
void closeFolder(QmpClient &client, const QUuid &uuid, const QString &id)
{
    (void)runCommand(client, u"chardev-remove"_s, {{u"id"_s, id}});
    // Only there for a folder that was added while the VM ran.
    (void)Systemd::stop(Paths::cardUnitName(uuid, id), HelperTimeoutMs);
}

/// The changes of one VM, over one connection.
class Session
{
public:
    Session(const KnownVm &vm, QString runtimeDir, RunningConfig running, QmpClient client)
        : m_wanted(vm.validConfig())
        , m_vm(vm)
        , m_runtimeDir(std::move(runtimeDir))
        , m_running(std::move(running))
        , m_client(std::move(client))
        , m_context(generationContext(m_wanted, vm.folder, m_runtimeDir))
    {
    }

    HotplugReport run()
    {
        finishRemovals(m_client, m_running, m_runtimeDir);
        takeOverUsbDevices();
        Plan todo = plan(m_running, m_wanted);
        m_report.waiting = todo.waiting;
        const Result<QJsonValue> status = m_client.execute(u"query-status"_s, {}, 5000);
        m_guestRuns = status && status->toObject().value("running"_L1).toBool();
        for (const Step &step : std::as_const(todo.steps)) {
            if (const Status done = perform(step); !done) {
                m_report.waiting.append(done.error().fullText());
            }
            // After each step, so that an interruption leaves a true description.
            remember();
        }
        applyBootOrder();
        applyCpuLimit();
        takeOverUnseen();
        takeOverUsbDevices();
        orderAs(m_running.config.disks, m_wanted.disks);
        orderAs(m_running.config.nics, m_wanted.nics);
        orderAs(m_running.config.sharedFolders, m_wanted.sharedFolders);
        remember();
        if (m_report.waiting.isEmpty() && VmControl::hasPendingChanges(m_vm, m_runtimeDir)) {
            m_report.waiting.append(i18n("Settings other than disks, network cards, shared folders, processors and memory count from the next start."));
        }
        return m_report;
    }

private:
    void remember()
    {
        if (const Status saved = m_running.save(m_runtimeDir); !saved) {
            m_report.waiting.append(saved.error().fullText());
        }
    }

    Status perform(const Step &step)
    {
        switch (step.kind) {
        case Step::Kind::RemoveDisk:
            return removeDisk(step.id);
        case Step::Kind::RemoveNic:
            return removeNic(step.id);
        case Step::Kind::AddController:
            return addController();
        case Step::Kind::AddDisk:
            return addDisk(*std::ranges::find(m_wanted.disks, step.id, &DiskConfig::id));
        case Step::Kind::SetLimits:
            return setLimits(*std::ranges::find(m_wanted.disks, step.id, &DiskConfig::id));
        case Step::Kind::AddNic:
            return addNic(*std::ranges::find(m_wanted.nics, step.id, &NicConfig::id));
        case Step::Kind::SetCable:
            return setCable(*std::ranges::find(m_wanted.nics, step.id, &NicConfig::id));
        case Step::Kind::SetPort:
            return setPort(*std::ranges::find(m_wanted.nics, step.id, &NicConfig::id));
        case Step::Kind::SetProcessors:
            return setProcessors();
        case Step::Kind::AddMemory:
            return addMemory();
        case Step::Kind::RemoveFolder:
            return removeFolder(step.id);
        case Step::Kind::AddFolder:
            return addFolder(*std::ranges::find(m_wanted.sharedFolders, step.id, &SharedFolderConfig::id));
        }
        return {};
    }

    Status execute(const QString &command, const QJsonObject &arguments)
    {
        return runCommand(m_client, command, arguments);
    }

    /// Gives QEMU the parts of a device. When one is refused, those before it are taken back.
    Status addParts(const QList<PlugCommand> &commands)
    {
        for (qsizetype i = 0; i < commands.size(); ++i) {
            const Status added = execute(commands.at(i).command, commands.at(i).arguments);
            if (added) {
                continue;
            }
            for (qsizetype done = i - 1; done >= 0; --done) {
                takeBack(commands.at(done));
            }
            return added;
        }
        return {};
    }

    /// The number of queues of a disk follows the processors QEMU has, not those that wait for the next start.
    [[nodiscard]] VmConfig partsConfig() const
    {
        VmConfig config = m_wanted;
        config.cpu = m_running.config.cpu;
        return config;
    }

    Status addParts(const QStringList &arguments)
    {
        const Result<QList<PlugCommand>> commands = PlugCommands::fromArguments(arguments);
        return commands ? addParts(*commands) : Status(fail(commands.error()));
    }

    void takeBack(const PlugCommand &command)
    {
        const QJsonObject id{{u"id"_s, command.arguments.value("id"_L1)}};
        if (command.command == u"object-add"_s) {
            (void)execute(u"object-del"_s, id);
        } else if (command.command == u"netdev_add"_s) {
            (void)execute(u"netdev_del"_s, id);
        } else if (command.command == u"blockdev-add"_s) {
            (void)execute(u"blockdev-del"_s, {{u"node-name"_s, command.arguments.value("node-name"_L1)}});
        }
    }

    [[nodiscard]] bool hasDevice(const QString &device)
    {
        const Result<QJsonValue> reply = m_client.execute(u"qom-list"_s, {{u"path"_s, u"/machine/peripheral"_s}});
        const QJsonArray entries = reply ? reply->toArray() : QJsonArray();
        return !reply || std::ranges::any_of(entries, [&device](const QJsonValue &entry) {
            return entry.toObject().value("name"_L1).toString() == device;
        });
    }

    /// Asks the guest to release a device and waits until it did (PLUG-5). @p device is an
    /// identifier, or a path for a processor.
    Status unplug(const QString &device, const QString &what)
    {
        if (!m_guestRuns) {
            return fail(ErrorCode::WrongState, i18n("The guest cannot release %1 while the VM is paused.", what));
        }
        (void)m_client.takeEvents();
        const Status asked = execute(u"device_del"_s, {{u"id"_s, device}});
        const QDeadlineTimer deadline(ReleaseTimeoutMs);
        QDeadlineTimer nextQuestion(AskAgainMs);
        while (!deadline.hasExpired()) {
            if (nextQuestion.hasExpired()) {
                // A guest that was still busy with the arrival of a device forgets the first question.
                // While it is at work on it, QEMU refuses this one.
                (void)execute(u"device_del"_s, {{u"id"_s, device}});
                nextQuestion.setRemainingTime(AskAgainMs);
            }
            const Result<QJsonValue> alive = m_client.execute(u"query-status"_s, {}, 5000);
            if (!alive) {
                return fail(alive.error());
            }
            const QList<QmpEvent> events = m_client.takeEvents();
            for (const QmpEvent &event : events) {
                const bool same = event.data.value("device"_L1).toString() == device || event.data.value("path"_L1).toString() == device;
                if (same && event.name == u"DEVICE_DELETED"_s) {
                    return {};
                }
                if (same && event.name == u"DEVICE_UNPLUG_GUEST_ERROR"_s) {
                    return fail(ErrorCode::Busy, i18n("The guest refuses to release %1. It goes away at the next start.", what));
                }
            }
            // An earlier request can still be waiting; anything else that is refused is final.
            if (!asked && !asked.error().fullText().contains("unplug"_L1)) {
                return asked;
            }
            QThread::msleep(100);
        }
        return fail(ErrorCode::Busy, i18n("The guest does not release %1. It goes away at the next start.", what));
    }

    /// As unplug(), for a device that the guest may have released after an earlier request.
    Status unplugDevice(const QString &device, const QString &what)
    {
        return hasDevice(device) ? unplug(device, what) : Status{};
    }

    Status removeDisk(const QString &id)
    {
        const auto found = std::ranges::find(m_running.config.disks, id, &DiskConfig::id);
        if (found == m_running.config.disks.end()) {
            return {};
        }
        const QString text = diskText(*found);
        if (const Status released = unplugDevice(id + u"-dev"_s, text); !released) {
            return released;
        }
        // The disk stays in the description as long as QEMU has its image open.
        if (const Status closed = closeImage(m_client, *found, m_runtimeDir); !closed) {
            return closed;
        }
        m_running.config.disks.erase(found);
        m_report.applied.append(i18n("Removed %1.", text));
        return {};
    }

    Status addController()
    {
        if (const Status added = addParts(CommandLine::scsiControllerArguments(partsConfig())); !added) {
            return added;
        }
        m_running.config.scsiController = m_wanted.scsiController;
        return {};
    }

    Status addDisk(DiskConfig disk)
    {
        if (std::ranges::contains(m_running.config.disks, disk.id, &DiskConfig::id)) {
            // The old one is still there, which is reported already.
            return {};
        }
        if (disk.bus == DiskBus::VirtioScsi && !m_running.config.scsiController) {
            return fail(ErrorCode::Failure, i18n("%1 comes at the next start: the VM did not get its controller.", diskText(disk)));
        }
        // The boot order follows when all disks are there.
        disk.bootIndex.reset();
        if (const Status given = giveDiskKey(disk); !given) {
            return fail(given.error().code, i18n("%1 comes at the next start.", diskText(disk)), {given.error().fullText()});
        }
        const Status added = addParts(CommandLine::diskArguments(partsConfig(), disk, m_context));
        if (disk.encrypted) {
            (void)execute(u"object-del"_s, {{u"id"_s, QString(CommandLine::DiskKeyObject)}});
        }
        if (!added) {
            return fail(ErrorCode::Failure, i18n("%1 could not be added.", diskText(disk)), {added.error().fullText()});
        }
        m_running.config.disks.append(disk);
        m_report.applied.append(i18n("Added %1.", diskText(disk)));
        return {};
    }

    /// STO-12. The connection with QEMU is a socket that only the user can open.
    Status giveDiskKey(const DiskConfig &disk)
    {
        if (!disk.encrypted) {
            return {};
        }
        // askForPassword() did the asking. Here a shutdown of the VM would wait for the answer.
        const Result<QByteArray> password = DiskKey::needed();
        if (!password) {
            return fail(password.error());
        }
        if (const Status opens = EncryptedDisks::open(VmStore::resolvePath(m_vm.folder, disk.file)); !opens) {
            return opens;
        }
        // Of a start whose program was ended before it could clean up.
        (void)execute(u"object-del"_s, {{u"id"_s, QString(CommandLine::DiskKeyObject)}});
        return execute(u"object-add"_s,
                       {{u"qom-type"_s, u"secret"_s},
                        {u"id"_s, QString(CommandLine::DiskKeyObject)},
                        {u"data"_s, QString::fromLatin1(password->toBase64())},
                        {u"format"_s, u"base64"_s}});
    }

    /// STO-10.
    Status setLimits(const DiskConfig &disk)
    {
        const QJsonObject limits = CommandLine::throttleLimits(disk.limits);
        Status changed =
            execute(u"qom-set"_s,
                    {{u"path"_s, QString(u"/objects/"_s + CommandLine::limitsObject(disk.id))}, {u"property"_s, u"limits"_s}, {u"value"_s, limits}});
        if (!changed) {
            // The VM started without a limit for this disk. Then its device can have one.
            QString device = disk.id + u"-dev"_s;
            if (disk.bus == DiskBus::VirtioBlk) {
                device = u"/machine/peripheral/%1/virtio-backend"_s.arg(device);
            } else if (disk.bus == DiskBus::Usb) {
                // The adapter has the disk as a device of its own behind it.
                device = u"/machine/peripheral/%1/%1.0/legacy[0]"_s.arg(device);
            }
            changed = execute(u"block_set_io_throttle"_s,
                              {{u"id"_s, device},
                               {u"bps"_s, limits.value("bps-total"_L1)},
                               {u"bps_rd"_s, limits.value("bps-read"_L1)},
                               {u"bps_wr"_s, limits.value("bps-write"_L1)},
                               {u"iops"_s, limits.value("iops-total"_L1)},
                               {u"iops_rd"_s, limits.value("iops-read"_L1)},
                               {u"iops_wr"_s, limits.value("iops-write"_L1)}});
        }
        if (!changed) {
            return fail(changed.error().code, i18n("The speed limit of %1 counts from the next start.", diskText(disk)), {changed.error().fullText()});
        }
        std::ranges::find(m_running.config.disks, disk.id, &DiskConfig::id)->limits = disk.limits;
        m_report.applied.append(disk.limits == DiskLimits{} ? i18n("%1 has no speed limit any more.", diskText(disk))
                                                            : i18n("Changed the speed limit of %1.", diskText(disk)));
        return {};
    }

    Status removeNic(const QString &id)
    {
        const auto found = std::ranges::find(m_running.config.nics, id, &NicConfig::id);
        if (found == m_running.config.nics.end()) {
            return {};
        }
        const QString text = nicText(*found);
        if (const Status released = unplugDevice(id + u"-dev"_s, text); !released) {
            return released;
        }
        // Its filter is a part of the network connection that goes now.
        Capture::endWith(m_client, m_wanted.uuid, id);
        if (found->backend != NicBackend::None) {
            (void)execute(u"netdev_del"_s, {{u"id"_s, id}});
        }
        if (found->backend == NicBackend::Internal) {
            QFile::remove(CommandLine::cardRequestFile(m_runtimeDir, m_wanted.uuid, *found));
        }
        // Only there for a card that was added while the VM ran.
        (void)Systemd::stop(Paths::cardUnitName(m_wanted.uuid, id), HelperTimeoutMs);
        m_running.config.nics.erase(found);
        if (!std::ranges::contains(m_wanted.nics, id, &NicConfig::id)) {
            m_report.applied.append(i18n("Removed %1.", text));
        }
        return {};
    }

    /// Starts what the card needs next to QEMU, in a unit that ends with the VM (PLUG-9).
    Status startCardUnit(const NicConfig &nic)
    {
        VmConfig onlyThis = m_wanted;
        onlyThis.nics = {nic};
        onlyThis.sharedFolders.clear();
        UnitSpec unit = partOfVm(nic.id, i18n("Network card %1 of %2", nic.id, m_wanted.name));
        QString socket;
        if (nic.backend == NicBackend::Internal) {
            if (const Status prepared = VmControl::prepareNetworks(onlyThis, m_runtimeDir); !prepared) {
                return prepared;
            }
            unit.companions = VmControl::networkSwitches(onlyThis, m_runtimeDir);
            unit.remains = true;
            unit.execStart = {QStandardPaths::findExecutable(u"true"_s)};
        } else {
            onlyThis.tpm.enabled = false;
            onlyThis.agents = {};
            const QList<HelperCommand> helpers = CommandLine::helperCommands(onlyThis, m_context, helperPrograms());
            const HelperCommand &helper = helpers.constFirst();
            socket = helper.readySocket;
            QFile::remove(socket);
            unit.execStart = QStringList{helper.program, u"--foreground"_s} + helper.arguments;
        }
        return startUnit(unit, socket, nicText(nic));
    }

    /// A unit that ends with the VM, for something that @p id needs next to QEMU.
    [[nodiscard]] UnitSpec partOfVm(const QString &id, const QString &description) const
    {
        UnitSpec unit;
        unit.name = Paths::cardUnitName(m_wanted.uuid, id);
        unit.description = description;
        unit.partOf = Paths::unitName(m_wanted.uuid);
        unit.slice = u"app-plasmavm.slice"_s;
        unit.timeoutStopSec = 10;
        unit.workingDirectory = m_vm.folder;
        return unit;
    }

    /// Starts a unit and waits for its socket, when it has one.
    static Status startUnit(const UnitSpec &unit, const QString &socket, const QString &what)
    {
        (void)Systemd::stop(unit.name, HelperTimeoutMs);
        if (const Status started = Systemd::startTransient(unit, HelperTimeoutMs); !started) {
            return started;
        }
        const QDeadlineTimer deadline(HelperTimeoutMs);
        while (!socket.isEmpty() && !QFileInfo::exists(socket)) {
            const UnitState state = Systemd::state(unit.name).value_or(UnitState::Absent);
            if (deadline.hasExpired() || state == UnitState::Failed || state == UnitState::Absent) {
                return fail(ErrorCode::Failure,
                            i18n("The program for %1 did not start.", what),
                            Systemd::journalTail(unit.name, QDateTime::currentDateTime().addSecs(-30), 5));
            }
            QThread::msleep(20);
        }
        return {};
    }

    /// Gives QEMU the open files for a place on a bridge, under names instead of numbers.
    Status passBridgePort(const NicConfig &nic, QList<PlugCommand> &commands)
    {
        const Result<int> tap = attachToBridge(Paths::bridgeHelper(), nic.bridge);
        if (!tap) {
            return fail(tap.error());
        }
        const auto closeTap = qScopeGuard([&tap] {
            ::close(*tap);
        });
        const auto netdev = std::ranges::find(commands, u"netdev_add"_s, &PlugCommand::command);
        const auto pass = [&](const QString &key, int file) -> Status {
            const QString name = nic.id + u'-' + key;
            const std::array<int, 1> files{file};
            const Result<QJsonValue> passed = m_client.execute(u"getfd"_s, {{u"fdname"_s, name}}, 5000, files);
            if (!passed) {
                return fail(passed.error());
            }
            netdev->arguments.insert(key, name);
            return {};
        };
        if (const Status passed = pass(u"fd"_s, *tap); !passed) {
            return passed;
        }
        if (netdev->arguments.contains(u"vhostfd"_s)) {
            const int vhost = ::open("/dev/vhost-net", O_RDWR | O_CLOEXEC);
            if (vhost < 0) {
                netdev->arguments.remove(u"vhostfd"_s);
                netdev->arguments.remove(u"vhost"_s);
                return {};
            }
            const auto closeVhost = qScopeGuard([vhost] {
                ::close(vhost);
            });
            return pass(u"vhostfd"_s, vhost);
        }
        return {};
    }

    Status addNic(const NicConfig &nic)
    {
        if (std::ranges::contains(m_running.config.nics, nic.id, &NicConfig::id)) {
            // The guest kept the card as it was, which is reported already. Its network must stay too.
            return {};
        }
        const bool needsUnit = nic.backend == NicBackend::Passt || nic.backend == NicBackend::Internal;
        const Status added = [&]() -> Status {
            if (needsUnit) {
                if (const Status started = startCardUnit(nic); !started) {
                    return started;
                }
            }
            Result<QList<PlugCommand>> commands = PlugCommands::fromArguments(CommandLine::nicArguments(m_wanted, nic, m_context));
            if (!commands) {
                return fail(commands.error());
            }
            if (nic.backend == NicBackend::Bridge) {
                if (const Status passed = passBridgePort(nic, *commands); !passed) {
                    return passed;
                }
            }
            return addParts(*commands);
        }();
        if (!added) {
            if (needsUnit) {
                (void)Systemd::stop(Paths::cardUnitName(m_wanted.uuid, nic.id), HelperTimeoutMs);
            }
            return fail(ErrorCode::Failure, i18n("%1 could not be connected.", nicText(nic)), {added.error().fullText()});
        }
        m_running.config.nics.append(nic);
        m_report.applied.append(i18n("Connected %1.", nicText(nic)));
        if (!nic.cable) {
            (void)execute(u"set_link"_s, {{u"name"_s, QString(nic.id + u"-dev"_s)}, {u"up"_s, false}});
        }
        return {};
    }

    Status removeFolder(const QString &id)
    {
        const auto found = std::ranges::find(m_running.config.sharedFolders, id, &SharedFolderConfig::id);
        if (found == m_running.config.sharedFolders.end()) {
            return {};
        }
        const QString text = folderText(*found);
        if (const Status released = unplugDevice(id + u"-dev"_s, text); !released) {
            return released;
        }
        closeFolder(m_client, m_wanted.uuid, id);
        m_running.config.sharedFolders.erase(found);
        m_report.applied.append(i18n("Removed %1.", text));
        return {};
    }

    Status addFolder(const SharedFolderConfig &folder)
    {
        if (std::ranges::contains(m_running.config.sharedFolders, folder.id, &SharedFolderConfig::id)) {
            // The guest kept the old one, which is reported already.
            return {};
        }
        VmConfig onlyThis = m_wanted;
        onlyThis.nics.clear();
        onlyThis.tpm.enabled = false;
        onlyThis.agents = {};
        onlyThis.sharedFolders = {folder};
        const HelperCommand helper = CommandLine::helperCommands(onlyThis, m_context, helperPrograms()).constFirst();
        UnitSpec unit = partOfVm(folder.id, i18n("Shared folder %1 of %2", folder.name, m_wanted.name));
        unit.execStart = QStringList{helper.program} + helper.arguments;
        QFile::remove(helper.readySocket);
        const Status added = [&]() -> Status {
            if (const Status started = startUnit(unit, helper.readySocket, folderText(folder)); !started) {
                return started;
            }
            const QJsonObject address{{u"type"_s, u"unix"_s}, {u"data"_s, QJsonObject{{u"path"_s, helper.readySocket}}}};
            const QJsonObject backend{{u"type"_s, u"socket"_s}, {u"data"_s, QJsonObject{{u"addr"_s, address}, {u"server"_s, false}}}};
            if (const Status connected = execute(u"chardev-add"_s, {{u"id"_s, folder.id}, {u"backend"_s, backend}}); !connected) {
                return connected;
            }
            // Its connection is there, so only the device is left.
            return addParts(CommandLine::sharedFolderArguments(folder, m_context).sliced(2));
        }();
        if (!added) {
            closeFolder(m_client, m_wanted.uuid, folder.id);
            return fail(ErrorCode::Failure, i18n("%1 could not be added.", folderText(folder)), {added.error().fullText()});
        }
        m_running.config.sharedFolders.append(folder);
        m_report.applied.append(i18n("Added %1.", folderText(folder)));
        return {};
    }

    Status setCable(const NicConfig &nic)
    {
        if (const Status changed = execute(u"set_link"_s, {{u"name"_s, QString(nic.id + u"-dev"_s)}, {u"up"_s, nic.cable}}); !changed) {
            return changed;
        }
        std::ranges::find(m_running.config.nics, nic.id, &NicConfig::id)->cable = nic.cable;
        m_report.applied.append(nic.cable ? i18n("Plugged in the cable of %1.", nicText(nic)) : i18n("Pulled the cable of %1.", nicText(nic)));
        return {};
    }

    /// The switch reads the file again by itself.
    Status setPort(const NicConfig &nic)
    {
        const QString file = CommandLine::cardRequestFile(m_runtimeDir, m_wanted.uuid, nic);
        if (!QFileInfo::exists(file) || !QFileInfo::exists(CommandLine::cardSocket(m_runtimeDir, m_wanted.uuid, nic))) {
            // The VM or the switch was started by a version in which cards had no port of their own.
            return fail(ErrorCode::WrongState, i18n("The change of the port of %1 counts from the next start.", nicText(nic)));
        }
        if (const Status written = writeFileAtomic(file, CommandLine::cardRequest(nic.port)); !written) {
            return written;
        }
        std::ranges::find(m_running.config.nics, nic.id, &NicConfig::id)->port = nic.port;
        m_report.applied.append(i18n("Changed the port of %1 in the network %2.", nicText(nic), nic.network));
        return {};
    }

    Status setProcessors()
    {
        struct Place {
            int position = 0;
            QString type;
            QJsonObject properties;
            QString path;
        };
        const Result<QJsonValue> reply = m_client.execute(u"query-hotpluggable-cpus"_s);
        if (!reply) {
            return fail(reply.error());
        }
        const CpuConfig &cpu = m_running.config.cpu;
        QList<Place> places;
        const QJsonArray entries = reply->toArray();
        for (const auto &entry : entries) {
            const QJsonObject object = entry.toObject();
            const QJsonObject properties = object.value("props"_L1).toObject();
            const int core = properties.value("socket-id"_L1).toInt() * cpu.cores + properties.value("core-id"_L1).toInt();
            places.append({(core * cpu.threads) + properties.value("thread-id"_L1).toInt(),
                           object.value("type"_L1).toString(),
                           properties,
                           object.value("qom-path"_L1).toString()});
        }
        // The lowest places are always the ones in use, as at a start with the same number.
        std::ranges::sort(places, {}, &Place::position);
        const int target = m_wanted.cpu.inUse;
        Status result;
        for (const Place &place : std::as_const(places)) {
            if (place.position < target && place.path.isEmpty()) {
                QJsonObject arguments = place.properties;
                arguments.insert(u"driver"_s, place.type);
                arguments.insert(u"id"_s, u"cpu%1"_s.arg(place.position));
                result = execute(u"device_add"_s, arguments);
                if (!result) {
                    break;
                }
                m_running.config.cpu.inUse = place.position + 1;
            }
        }
        for (const Place &place : std::as_const(places) | std::views::reverse) {
            if (!result || place.position < target) {
                break;
            }
            if (!place.path.isEmpty()) {
                result = unplug(place.path, i18n("a processor"));
                if (result) {
                    m_running.config.cpu.inUse = place.position;
                }
            }
        }
        // A guest that released only a part of a core has it in use as far as the description goes.
        const int rest = m_running.config.cpu.inUse % cpu.threads;
        m_running.config.cpu.inUse += rest == 0 ? 0 : cpu.threads - rest;
        if (result) {
            m_report.applied.append(i18np("The VM has %1 processor now.", "The VM has %1 processors now.", target));
        }
        return result;
    }

    Status addMemory()
    {
        const QList<MemoryModule> modules = modulesFor(m_running, m_wanted.memory.sizeMiB);
        for (const MemoryModule &module : modules) {
            if (const Status added = addParts(CommandLine::memoryModuleArguments(module, m_running.sharedMemory)); !added) {
                return fail(ErrorCode::Failure, i18n("The memory could not be added."), {added.error().fullText()});
            }
            m_running.modules.append(module);
            m_running.config.memory.sizeMiB += module.sizeMiB;
        }
        m_report.applied.append(i18n("The VM has %1 MiB of memory now.", m_wanted.memory.sizeMiB));
        return {};
    }

    /// ADV-5.
    void applyCpuLimit()
    {
        const int percent = m_wanted.hostShare.limitPercent;
        if (percent == m_running.config.hostShare.limitPercent) {
            return;
        }
        if (const Status changed = Systemd::setCpuLimit(Paths::unitName(m_wanted.uuid), percent); !changed) {
            m_report.waiting.append(i18n("The limit of the processor time counts from the next start. %1", changed.error().fullText()));
            return;
        }
        m_running.config.hostShare.limitPercent = percent;
        m_report.applied.append(percent == 0 ? i18n("The processor time is no longer limited.")
                                             : i18n("The processor time is limited to %1 percent of one processor.", percent));
    }

    /// The boot order counts for the next restart of the guest, so it can follow at once.
    void applyBootOrder()
    {
        struct Change {
            QString device;
            std::optional<int> *present;
            std::optional<int> wanted;
        };
        QList<Change> changes;
        const auto collect = [&changes](auto &present, const auto &wanted) {
            for (auto &item : present) {
                const auto next = std::ranges::find(wanted, item.id, &std::remove_cvref_t<decltype(item)>::id);
                if (next != wanted.end() && next->bootIndex != item.bootIndex) {
                    changes.append({item.id + u"-dev"_s, &item.bootIndex, next->bootIndex});
                }
            }
        };
        collect(m_running.config.disks, m_wanted.disks);
        collect(m_running.config.cdroms, m_wanted.cdroms);
        const auto set = [this](const QString &device, int index) {
            return execute(u"qom-set"_s, {{u"path"_s, QString(u"/machine/peripheral/"_s + device)}, {u"property"_s, u"bootindex"_s}, {u"value"_s, index}});
        };
        // First all of them out of the order: two devices cannot have the same place.
        for (const Change &change : std::as_const(changes)) {
            if (set(change.device, -1)) {
                change.present->reset();
            }
        }
        for (const Change &change : std::as_const(changes)) {
            if (change.wanted && !change.present->has_value() && set(change.device, *change.wanted)) {
                *change.present = change.wanted;
            }
        }
    }

    /// Differences that neither QEMU nor the guest has anything to do with.
    void takeOverUnseen()
    {
        VmConfig &present = m_running.config;
        present.name = m_wanted.name;
        present.description = m_wanted.description;
        present.os = m_wanted.os;
        present.revision = m_wanted.revision;
        present.lifecycle = m_wanted.lifecycle;
    }

    /// The watcher takes care of the devices themselves. The description only has to stay possible: the
    /// controller stays, and has no more devices than ports.
    void takeOverUsbDevices()
    {
        VmConfig after = m_running.config;
        after.usbDevices = m_wanted.usbDevices;
        if (Hardware::hasUsbController(after) == Hardware::hasUsbController(m_running.config)
            && Hardware::usedUsbPorts(after) <= Hardware::usbPorts(after.input)) {
            m_running.config.usbDevices = after.usbDevices;
        } else if (m_running.config.usbDevices.size() > 1 && m_wanted.usbDevices.isEmpty()) {
            // One stands for the controller.
            m_running.config.usbDevices.resize(1);
        }
    }

    VmConfig m_wanted;
    KnownVm m_vm;
    QString m_runtimeDir;
    RunningConfig m_running;
    QmpClient m_client;
    GenContext m_context;
    HotplugReport m_report;
    bool m_guestRuns = false;
};

} // namespace

Plan plan(const RunningConfig &running, const VmConfig &wanted)
{
    Plan result;
    if (running.config.machine.chipset != wanted.machine.chipset || running.config.machine.version != wanted.machine.version) {
        result.waiting.append(i18n("The changes take effect at the next start."));
        return result;
    }
    planDisks(running, wanted, result);
    planNics(running, wanted, result);
    planProcessors(running, wanted, result);
    planMemory(running, wanted, result);
    planFolders(running, wanted, result);
    return result;
}

void finishRemovals(QmpClient &client, RunningConfig &running, const QString &runtimeDir)
{
    const Result<QJsonValue> reply = client.execute(u"qom-list"_s, {{u"path"_s, u"/machine/peripheral"_s}});
    if (!reply) {
        return;
    }
    QSet<QString> devices;
    const QJsonArray entries = reply->toArray();
    for (const auto &entry : entries) {
        devices.insert(entry.toObject().value("name"_L1).toString());
    }
    const RunningConfig before = running;
    running.config.disks.removeIf([&](const DiskConfig &disk) {
        return canPlug(disk.bus) && !devices.contains(disk.id + u"-dev"_s) && closeImage(client, disk, runtimeDir);
    });
    running.config.nics.removeIf([&](const NicConfig &nic) {
        if (devices.contains(nic.id + u"-dev"_s)) {
            return false;
        }
        Capture::endWith(client, running.config.uuid, nic.id);
        if (nic.backend != NicBackend::None) {
            (void)runCommand(client, u"netdev_del"_s, {{u"id"_s, nic.id}});
        }
        if (nic.backend == NicBackend::Internal) {
            QFile::remove(CommandLine::cardRequestFile(runtimeDir, running.config.uuid, nic));
        }
        (void)Systemd::stop(Paths::cardUnitName(running.config.uuid, nic.id), HelperTimeoutMs);
        return true;
    });
    running.config.sharedFolders.removeIf([&](const SharedFolderConfig &folder) {
        if (folder.way != ShareWay::Virtiofs || devices.contains(folder.id + u"-dev"_s)) {
            return false;
        }
        closeFolder(client, running.config.uuid, folder.id);
        return true;
    });
    const bool controllerUsed = std::ranges::contains(running.config.disks, DiskBus::VirtioScsi, &DiskConfig::bus);
    if (running.config.scsiController && !controllerUsed && !devices.contains(u"scsi0"_s)) {
        (void)runCommand(client, u"object-del"_s, {{u"id"_s, u"scsi0-thread"_s}});
        running.config.scsiController.reset();
    }
    if (running != before) {
        (void)running.save(runtimeDir);
    }
}

QList<MemoryModule> modulesFor(const RunningConfig &running, qint64 sizeMiB)
{
    const qint64 more = sizeMiB - running.config.memory.sizeMiB;
    const CpuConfig &cpu = running.config.cpu;
    // Each NUMA node gets its share when it can be divided in whole steps.
    const int parts = cpu.numa && more % (cpu.sockets * Limits::MemoryStepMiB) == 0 ? cpu.sockets : 1;
    QList<MemoryModule> modules;
    int number = 0;
    for (int part = 0; part < parts; ++part) {
        while (std::ranges::contains(running.modules, u"dimm%1"_s.arg(number), &MemoryModule::id)) {
            ++number;
        }
        modules.append(MemoryModule{u"dimm%1"_s.arg(number), more / parts, part});
        ++number;
    }
    return modules;
}

namespace
{

/// Finds out the password that new encrypted disks need, before QEMU is locked. Without it they come at
/// the next start, which is told later.
void askForPassword(const KnownVm &vm, const QString &runtimeDir)
{
    const Result<RunningConfig> running = RunningConfig::load(runtimeDir);
    const Result<VmConfig> wanted = VmStore::load(vm.folder);
    if (!running || !wanted || !LocalAccess::open(vm.folder, *wanted, &running->config).isEmpty()) {
        return;
    }
    VmConfig added = *wanted;
    // Not from a plan: a place that is taken now can be free in a moment.
    added.disks.removeIf([&running](const DiskConfig &disk) {
        return !canPlug(disk.bus) || std::ranges::contains(running->config.disks, disk.file, &DiskConfig::file);
    });
    (void)EncryptedDisks::check(vm.folder, added);
}

} // namespace

Result<HotplugReport> apply(const KnownVm &vm)
{
    if (!vm.config) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration of this virtual machine cannot be read."));
    }
    const Result<QString> runtimeDir = Paths::runtimeDir(vm.config->uuid);
    if (!runtimeDir) {
        return fail(runtimeDir.error());
    }
    const QString socket = CommandLine::controlMonitorSocket(*runtimeDir);
    if (!QFileInfo::exists(socket)) {
        return HotplugReport{};
    }
    askForPassword(vm, *runtimeDir);
    // The connection is also the lock: only one program at a time changes the running hardware.
    Result<QmpClient> client = QmpClient::connectLocked(socket, 10000);
    if (!client) {
        return fail(client.error());
    }
    Result<RunningConfig> running = RunningConfig::load(*runtimeDir);
    if (!running) {
        return HotplugReport{{}, {i18n("The virtual machine was started by an older version. The changes take effect at its next start.")}};
    }
    // Somebody else may have saved newer settings while this waited for its turn.
    KnownVm present = vm;
    if (const Result<VmConfig> config = VmStore::load(vm.folder)) {
        present.config = *config;
    } else {
        return fail(config.error());
    }
    if (!LocalAccess::open(present.folder, *present.config, &running->config).isEmpty()) {
        return HotplugReport{{}, {i18n("The settings name things of this computer that nobody agreed to here. The next start asks for it.")}};
    }
    // The disks of such a run have layers that go away with it, so they stay as they are (THR-3).
    QStringList later;
    if (Throwaway::isActive(*runtimeDir) && present.config->disks != running->config.disks) {
        later.append(i18n("Changes to the disks count from the next start: this one keeps nothing."));
        present.config->disks = running->config.disks;
        present.config->scsiController = running->config.scsiController;
    }
    HotplugReport report = Session(present, *runtimeDir, std::move(*running), std::move(*client)).run();
    report.waiting += later;
    // After the connection is closed, because these make one of their own.
    Status usb = UsbControl::follow(present.validConfig().uuid, present.folder);
    if (usb) {
        usb = UsbControl::startWatcher(present.validConfig());
    }
    if (!usb) {
        report.waiting.append(usb.error().fullText());
    }
    return report;
}

} // namespace PlasmaVm::Hotplug
