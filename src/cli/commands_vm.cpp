// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Commands that create, list, change and remove virtual machines.

#include "commands_unattended.h"
#include "common.h"
#include "manage/inventory.h"
#include "manage/vmcopy.h"
#include "manage/vmexport.h"
#include "manage/vmimport.h"
#include "password.h"

#include "config/allocator.h"
#include "config/hardware.h"
#include "config/vmstore.h"
#include "host/hostcards.h"
#include "host/hostcheck.h"
#include "host/processor.h"
#include "host/qemuprobe.h"
#include "lifecycle/vmcontrol.h"
#include "osinfo/oslist.h"
#include "profile/appliances.h"
#include "profile/profile.h"
#include "qemu/commandline.h"
#include "qemu/qemuimg.h"
#include "registry/groups.h"
#include "registry/localaccess.h"
#include "snapshot/autosnapshots.h"
#include "storage/diskkey.h"
#include "storage/wallet.h"
#include "util/fileio.h"
#include "util/paths.h"
#include "util/process.h"

#include <KFormat>
#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QProcess>
#include <QTemporaryDir>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Cli
{

namespace
{

QString stateText(const KnownVm &vm)
{
    if (!vm.config) {
        return i18nc("VM state", "unreadable");
    }
    if (vm.duplicateUuid || vm.duplicateName) {
        return i18nc("VM state", "duplicate");
    }
    const Result<VmState> state = VmControl::state(*vm.config);
    return state ? toString(*state) : i18nc("VM state", "unknown");
}

QJsonArray drivesOf(const VmConfig &config)
{
    QJsonArray drives;
    for (const CdromConfig &drive : config.cdroms) {
        drives.append(QJsonObject{{u"id"_s, drive.id}, {u"file"_s, drive.file}});
    }
    return drives;
}

int runList(const Parsed &parsed)
{
    const Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    if (parsed.json()) {
        QJsonArray vms;
        // Only a help to find a VM, so the list does without them when they cannot be read.
        const Groups groups = Groups::load().value_or(Groups());
        for (const KnownVm &vm : world->discovery.vms) {
            QJsonObject object{{u"folder"_s, vm.folder}, {u"state"_s, stateText(vm)}};
            if (vm.config) {
                object.insert(u"name"_s, vm.config->name);
                object.insert(u"uuid"_s, Paths::uuidText(vm.config->uuid));
                object.insert(u"cpus"_s, vm.config->cpu.total());
                object.insert(u"memoryMiB"_s, vm.config->memory.sizeMiB);
                object.insert(u"autostart"_s, vm.config->lifecycle.autostart);
                object.insert(u"template"_s, vm.config->isTemplate);
                object.insert(u"group"_s, groups.groupOf(vm.config->uuid));
                object.insert(u"cdroms"_s, drivesOf(*vm.config));
            }
            if (vm.error) {
                object.insert(u"error"_s, vm.error->fullText());
            }
            vms.append(object);
        }
        QJsonArray problems;
        for (const LocationProblem &problem : world->discovery.problems) {
            problems.append(QJsonObject{{u"location"_s, problem.location}, {u"message"_s, problem.message}});
        }
        printJson(QJsonObject{{u"vms"_s, vms}, {u"problems"_s, problems}});
        return Exit::Success;
    }

    if (world->discovery.vms.isEmpty()) {
        out() << i18n("No virtual machines yet. Create one with: plasma-vm create <name> --disk 20G") << u"\n"_s;
    } else {
        QList<QStringList> rows{
            {i18nc("column", "NAME"), i18nc("column", "STATE"), i18nc("column", "CPUS"), i18nc("column", "MEMORY"), i18nc("column", "FOLDER")}};
        for (const KnownVm &vm : world->discovery.vms) {
            if (vm.config) {
                rows.append({vm.config->name,
                             vm.config->isTemplate ? i18nc("in the column with the state", "template") : stateText(vm),
                             QString::number(vm.config->cpu.total()),
                             formatMemory(vm.config->memory.sizeMiB),
                             vm.folder});
            } else {
                rows.append({QFileInfo(vm.folder).fileName(), stateText(vm), u"-"_s, u"-"_s, vm.folder});
            }
        }
        printTable(rows);
    }
    for (const KnownVm &vm : world->discovery.vms) {
        if (vm.error) {
            err() << u"\n"_s << vm.folder << u": "_s << vm.error->fullText() << u"\n"_s;
        }
    }
    for (const LocationProblem &problem : world->discovery.problems) {
        err() << u"\n"_s << i18n("Location %1: %2", problem.location, problem.message) << u"\n"_s;
    }
    out().flush();
    err().flush();
    return Exit::Success;
}

int runStatus(const Parsed &parsed)
{
    const Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    const Result<KnownVm> vm = findReadableVm(*world, parsed.positional.at(0));
    if (!vm) {
        return reportError(vm.error());
    }
    const VmConfig &config = vm->validConfig();
    const bool duplicate = vm->duplicateUuid || vm->duplicateName;

    VmStatus status;
    if (!duplicate) {
        const Result<VmStatus> queried = VmControl::status(*vm);
        if (!queried) {
            return reportError(queried.error());
        }
        status = *queried;
    } else {
        status.warnings.append(i18n("Another known virtual machine has the same name or identity. Give one of them a new identity before starting it."));
    }
    const QString state = duplicate ? i18nc("VM state", "duplicate") : toString(status.state);

    const GuestFacts guest = status.state == VmState::Running ? VmControl::guestFacts(config) : GuestFacts{};

    if (parsed.json()) {
        QJsonObject object{
            {u"name"_s, config.name},
            {u"uuid"_s, Paths::uuidText(config.uuid)},
            {u"folder"_s, vm->folder},
            {u"state"_s, state},
            {u"pendingChanges"_s, status.pendingChanges},
            {u"throwaway"_s, status.throwaway},
            {u"warnings"_s, QJsonArray::fromStringList(status.warnings)},
        };
        if (status.lastExit) {
            object.insert(u"lastExit"_s,
                          QJsonObject{
                              {u"time"_s, status.lastExit->time.toUTC().toString(Qt::ISODate)},
                              {u"reason"_s, toString(status.lastExit->reason)},
                              {u"clean"_s, status.lastExit->clean()},
                              {u"serviceResult"_s, status.lastExit->serviceResult},
                              {u"exitCode"_s, status.lastExit->exitCode},
                              {u"exitStatus"_s, status.lastExit->exitStatus},
                              {u"summary"_s, status.lastExit->summary()},
                          });
        }
        if (!guest.isEmpty()) {
            object.insert(u"guest"_s,
                          QJsonObject{
                              {u"hostName"_s, guest.hostName},
                              {u"system"_s, guest.system},
                              {u"addresses"_s, QJsonArray::fromStringList(guest.addresses)},
                          });
        }
        printJson(object);
        return Exit::Success;
    }

    QList<QStringList> rows{
        {i18n("Name:"), config.name},
        {i18n("State:"), state},
        {i18n("Identity:"), Paths::uuidText(config.uuid)},
        {i18n("Folder:"), vm->folder},
        {i18n("Processors:"), Hardware::processors(config.cpu)},
        {i18n("Memory:"), formatMemory(config.memory.sizeMiB)},
        {i18n("Machine type:"), config.machine.version},
        {i18n("Autostart:"), config.lifecycle.autostart ? i18n("yes") : i18n("no")},
    };
    if (!guest.hostName.isEmpty()) {
        rows.append({i18n("Name of the guest:"), guest.hostName});
    }
    if (!guest.system.isEmpty()) {
        rows.append({i18n("System of the guest:"), guest.system});
    }
    if (!guest.addresses.isEmpty()) {
        rows.append({i18n("Addresses:"), guest.addresses.join(u", "_s)});
    }
    if (status.lastExit) {
        rows.append({i18n("Last run:"), status.lastExit->summary() + u" ("_s + status.lastExit->time.toLocalTime().toString(Qt::ISODate) + u')'});
    }
    if (status.throwaway) {
        rows.append({i18n("Kept:"), i18n("nothing of this run")});
    }
    if (status.pendingChanges) {
        rows.append({i18n("Changes pending:"), i18n("yes, they apply at the next start")});
    }
    printTable(rows);
    for (const QString &warning : std::as_const(status.warnings)) {
        out() << i18n("Warning: %1", warning) << u"\n"_s;
    }
    out().flush();
    return Exit::Success;
}

/// Reads one option with a fixed list of choices into @p target.
template<typename E>
Status readChoice(const Parsed &parsed, const QString &option, const QList<E> &choices, E &target)
{
    if (!parsed.isSet(option)) {
        return {};
    }
    const Result<E> choice = parseChoice(parsed.value(option), choices);
    if (!choice) {
        return fail(ErrorCode::Usage, u"--"_s + option + u": "_s + choice.error().message);
    }
    target = *choice;
    return {};
}

Status readSwitch(const Parsed &parsed, const QString &option, bool &target)
{
    if (!parsed.isSet(option)) {
        return {};
    }
    const Result<bool> enabled = parseBool(parsed.value(option));
    if (!enabled) {
        return fail(enabled.error());
    }
    target = *enabled;
    return {};
}

/// The hardware options of `create`, on top of the defaults for the system (CLI-11).
Status readHardware(const Parsed &parsed, HardwareProfile &hardware)
{
    // The chipset comes first: it decides what the others can be.
    Chipset chipset = hardware.chipset;
    if (const Status read = readChoice(parsed, u"machine"_s, {Chipset::Q35, Chipset::I440fx}, chipset); !read) {
        return read;
    }
    Hardware::fitTo(hardware, chipset);
    const Accel accel = parsed.value(u"accel"_s) == u"tcg"_s ? Accel::Tcg : Accel::Kvm;
    for (const Status &read : {
             readChoice(parsed, u"firmware"_s, {Firmware::Bios, Firmware::Uefi}, hardware.firmware),
             readSwitch(parsed, u"secure-boot"_s, hardware.secureBoot),
             readSwitch(parsed, u"tpm"_s, hardware.tpm),
             readChoice(parsed, u"clock"_s, {ClockBase::Utc, ClockBase::LocalTime}, hardware.clock),
             readChoice(parsed, u"cpu"_s, Hardware::cpuModels(accel), hardware.cpu),
             readChoice(parsed, u"disk-bus"_s, Hardware::diskBuses(chipset), hardware.disk),
             readChoice(parsed, u"nic-model"_s, Hardware::nicModels(chipset), hardware.nic),
             readChoice(parsed, u"video"_s, Hardware::videoModels(), hardware.video),
             readChoice(parsed, u"sound"_s, Hardware::soundModels(chipset), hardware.sound),
             readChoice(parsed, u"sound-output"_s, {SoundOutput::Off, SoundOutput::PipeWire}, hardware.soundOutput),
         }) {
        if (!read) {
            return read;
        }
    }
    if (parsed.isSet(u"secure-boot"_s) && hardware.secureBoot && !parsed.isSet(u"firmware"_s)) {
        hardware.firmware = Firmware::Uefi;
    }
    if (hardware.firmware == Firmware::Bios) {
        if (parsed.isSet(u"secure-boot"_s) && hardware.secureBoot) {
            return fail(ErrorCode::Usage, i18n("Secure Boot needs --firmware uefi."));
        }
        hardware.secureBoot = false;
    }
    return {};
}

int runCreate(const Parsed &parsed)
{
    VmManager::CreateRequest request;
    request.options.name = parsed.positional.at(0);
    request.options.description = parsed.value(u"description"_s);
    const int sources = static_cast<int>(parsed.isSet(u"disk"_s)) + static_cast<int>(parsed.isSet(u"image"_s)) + static_cast<int>(parsed.isSet(u"import"_s));
    if (sources > 1) {
        return reportError(Error{ErrorCode::Usage, i18n("Give only one of --disk, --image and --import."), {}});
    }
    if (parsed.isSet(u"iso"_s)) {
        request.iso = QDir::cleanPath(QDir(parsed.value(u"iso"_s)).absolutePath());
    }

    // The operating system decides the defaults; the ISO file can tell which one it is.
    std::optional<OsEntry> os;
    if (parsed.isSet(u"os"_s)) {
        request.options.os = parsed.value(u"os"_s);
        os = OsList::find(request.options.os);
    } else if (request.iso) {
        os = OsList::detect(*request.iso);
        if (os) {
            request.options.os = os->id;
        }
    }
    if (parsed.isSet(u"drivers-iso"_s)) {
        request.driversIso = QDir::cleanPath(QDir(parsed.value(u"drivers-iso"_s)).absolutePath());
    }
    ResourceDefaults resources;
    if (os) {
        os->image32Bit = request.iso && OsList::is32BitWindows(*request.iso);
        resources = Profiles::resources(*os);
        request.options.cores = resources.cpus;
        request.options.memoryMiB = resources.memoryMiB;
        request.options.hardware = Profiles::hardware(*os, request.driversIso.has_value());
    }
    const bool isInstalled = parsed.isSet(u"image"_s) || parsed.isSet(u"import"_s);
    if (isInstalled) {
        Profiles::fitToInstalledDisk(request.options.hardware, os, {});
    }
    if (const Status chosen = readHardware(parsed, request.options.hardware); !chosen) {
        return reportError(chosen.error());
    }

    if (parsed.isSet(u"cpus"_s) && (parsed.isSet(u"sockets"_s) || parsed.isSet(u"cores"_s))) {
        return reportError(Error{ErrorCode::Usage, i18n("Give either --cpus, or --sockets and --cores."), {}});
    }
    for (const auto &[option, number] :
         {std::pair{u"cpus"_s, &request.options.cores}, {u"cores"_s, &request.options.cores}, {u"sockets"_s, &request.options.sockets}}) {
        if (parsed.isSet(option)) {
            bool ok = false;
            *number = parsed.value(option).toInt(&ok);
            if (!ok) {
                return reportError(Error{ErrorCode::Usage, i18n("--%1 needs a number.", option), {}});
            }
        }
    }
    if (parsed.isSet(u"memory"_s)) {
        const Result<qint64> bytes = parseSize(parsed.value(u"memory"_s), u'M');
        if (!bytes) {
            return reportError(bytes.error());
        }
        request.options.memoryMiB = *bytes / (1024LL * 1024);
    }
    if (parsed.value(u"accel"_s) == u"tcg"_s) {
        request.options.accel = Accel::Tcg;
    } else if (parsed.isSet(u"accel"_s) && parsed.value(u"accel"_s) != u"kvm"_s) {
        return reportError(Error{ErrorCode::Usage, i18n("--accel must be kvm or tcg."), {}});
    }
    const Result<VmManager::NicLink> link = parseNicLink(parsed, u"nic"_s);
    if (!link) {
        return reportError(link.error());
    }
    request.nic = link->backend != NicBackend::None;
    request.nicLink = *link;
    if (const Appliance *appliance = os ? Appliances::find(os->id) : nullptr) {
        request.extraNics = appliance->nics - 1;
    }
    if (parsed.isSet(u"nics"_s)) {
        bool ok = false;
        const int cards = parsed.value(u"nics"_s).toInt(&ok);
        if (!ok || cards < 1 || cards > Limits::MaxNics || !request.nic) {
            return reportError(Error{ErrorCode::Usage, i18n("--nics needs a number from 1 to %1, and a first network card.", Limits::MaxNics), {}});
        }
        request.extraNics = cards - 1;
    }
    request.location = parsed.value(u"location"_s);

    if (parsed.isSet(u"disk"_s)) {
        const Result<qint64> size = parseSize(parsed.value(u"disk"_s), u'G');
        if (!size) {
            return reportError(size.error());
        }
        request.disk = VmManager::DiskSource{VmManager::DiskSource::Kind::New, *size, {}, {}};
    } else if (parsed.isSet(u"image"_s)) {
        request.disk = VmManager::DiskSource{VmManager::DiskSource::Kind::UseInPlace, 0, parsed.value(u"image"_s), {}};
    } else if (parsed.isSet(u"import"_s)) {
        request.disk = VmManager::DiskSource{VmManager::DiskSource::Kind::Import, 0, parsed.value(u"import"_s), parsed.value(u"import-format"_s)};
    } else if (request.iso) {
        // An installation needs a disk to install on.
        request.disk = VmManager::DiskSource{VmManager::DiskSource::Kind::New, resources.diskBytes, {}, {}};
    }

    QString password;
    if (parsed.isSet(u"encrypt"_s)) {
        if (!request.disk || request.disk->kind == VmManager::DiskSource::Kind::UseInPlace) {
            return reportError(Error{ErrorCode::Usage, i18n("Only a new disk or the copy of an image can be encrypted."), {}});
        }
        const Result<QString> typed = Password::askNew();
        if (!typed) {
            return reportError(typed.error());
        }
        password = *typed;
        request.disk->encrypt = true;
    }
    Result<UnattendedAnswers> answers = readAnswers(parsed, request.options.name, request.iso.value_or(QString()));
    if (!answers) {
        return reportError(answers.error());
    }
    request.answers = std::move(answers->windows);
    request.linuxAnswers = std::move(answers->linux);
    const DiskKey::Scope scope(password);
    const Result<QString> folder = VmManager::create(request, terminalProgress(i18n("Importing")));
    if (!folder) {
        return reportError(folder.error());
    }
    out() << i18n("Created the virtual machine %1 in %2", request.options.name, *folder) << u"\n"_s;
    if (os) {
        out() << i18n("Operating system: %1 (%2 processors, %3 of memory)",
                      os->name,
                      request.options.sockets * request.options.cores,
                      formatMemory(request.options.memoryMiB))
              << u"\n"_s;
        const HardwareProfile &hardware = request.options.hardware;
        const QList<Profiles::DriverNote> notes =
            request.answers ? QList<Profiles::DriverNote>()
                            : Profiles::driverNotes(*os, hardware.disk, hardware.nic, request.driversIso.has_value(), isInstalled);
        for (const Profiles::DriverNote &note : notes) {
            out() << (note.isWarning ? i18n("Warning: %1", note.text) : i18n("Note: %1", note.text)) << u"\n"_s;
        }
    }
    if (request.answers) {
        out() << i18n(
            "%1 installs itself when you start the virtual machine. Until that is ready, the password of the account is in its folder, in a file that only you "
            "can read.",
            request.answers->edition.displayName)
              << u"\n"_s;
    }
    if (request.linuxAnswers) {
        out() << i18n("%1 installs itself when you start the virtual machine, and gets its packages from the Internet.", request.linuxAnswers->medium.name)
              << u"\n"_s;
    }
    if (!request.disk) {
        out() << i18n("Note: The virtual machine has no hard disk. Add one with: %1", u"plasma-vm disk add"_s) << u"\n"_s;
    }
    out().flush();
    return Exit::Success;
}

int runDelete(const Parsed &parsed)
{
    Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    const Result<KnownVm> vm = findReadableVm(*world, parsed.positional.at(0));
    if (!vm) {
        return reportError(vm.error());
    }
    if (isRunningFromFolder(*vm)) {
        return reportError(Error{ErrorCode::WrongState, i18n("%1 is running. Stop it first.", vm->validConfig().name), {}});
    }
    const bool keepDisks = parsed.isSet(u"keep-disks"_s);
    const QString question = keepDisks ? i18n("Delete the virtual machine %1 and keep its disk images?", vm->validConfig().name)
                                       : i18n("Delete the virtual machine %1 and the disk images inside its folder?", vm->validConfig().name);
    if (const int answer = confirm(parsed, question); answer != Exit::Success) {
        return answer;
    }

    const Result<bool> folderRemoved = VmManager::remove(*vm, keepDisks);
    if (folderRemoved && !keepDisks && vm->config && CommandLine::needsDiskKey(*vm->config)) {
        Wallet::remove(vm->config->uuid);
    }
    if (!folderRemoved) {
        return reportError(folderRemoved.error());
    }
    if (*folderRemoved) {
        out() << i18n("Deleted %1.", vm->validConfig().name) << u"\n"_s;
    } else {
        out() << i18n("Deleted %1. The folder %2 still holds other files and was kept.", vm->validConfig().name, vm->folder) << u"\n"_s;
    }
    out().flush();
    return Exit::Success;
}

int runClone(const Parsed &parsed)
{
    const Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    const Result<KnownVm> vm = findReadableVm(*world, parsed.positional.at(0));
    if (!vm) {
        return reportError(vm.error());
    }
    if (const int agreed = agreeToThings(parsed, *vm); agreed != Exit::Success) {
        return agreed;
    }
    const VmCopy::ClonePreview preview = VmCopy::preview(*vm);
    if (!preview.shared.isEmpty()) {
        out() << i18n("The clone can also:") << u"\n  "_s << preview.shared.join(u"\n  "_s) << u"\n"_s;
    }
    if (!preview.leftOut.isEmpty()) {
        out() << i18n("The clone does not get:") << u"\n  "_s << preview.leftOut.join(u"\n  "_s) << u"\n"_s;
    }
    if (preview.hasTpm) {
        out() << VmCopy::tpmText() << u"\n"_s;
    }
    out().flush();
    const VmCopy::CloneRequest request{parsed.positional.at(1), parsed.value(u"location"_s), parsed.isSet(u"linked"_s)};
    const Result<QString> folder = VmCopy::clone(*vm, request, terminalProgress(i18n("Copying")));
    if (!folder) {
        return reportError(folder.error());
    }
    out() << i18n("%1 is a clone of %2, in %3", request.name, vm->validConfig().name, *folder) << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int runExport(const Parsed &parsed)
{
    const Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    const Result<KnownVm> vm = findReadableVm(*world, parsed.positional.at(0));
    if (!vm) {
        return reportError(vm.error());
    }
    QString file = QFileInfo(parsed.positional.at(1)).absoluteFilePath();
    if (QFileInfo(file).isDir()) {
        file = QDir(file).filePath(vm->validConfig().name + VmExport::FileSuffix);
    }
    if (QFileInfo::exists(file)) {
        if (const int answer = confirm(parsed, i18n("Replace the file %1?", file)); answer != Exit::Success) {
            return answer;
        }
    }
    if (const int agreed = agreeToThings(parsed, *vm); agreed != Exit::Success) {
        return agreed;
    }
    if (const QStringList left = VmExport::leftOut(*vm); !left.isEmpty()) {
        out() << i18n("Not in the file:") << u"\n  "_s << left.join(u"\n  "_s) << u"\n"_s;
        out().flush();
    }
    if (const Status done = VmExport::exportTo(*vm, file, terminalProgress(i18n("Exporting"))); !done) {
        return reportError(done.error());
    }
    out() << i18n("%1 is in %2 (%3)", vm->validConfig().name, file, KFormat().formatByteSize(static_cast<double>(QFileInfo(file).size()))) << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int runImport(const Parsed &parsed)
{
    const QString file = QFileInfo(parsed.positional.at(0)).absoluteFilePath();
    const Result<VmImport::Preview> preview = VmImport::inspect(file);
    if (!preview) {
        return reportError(preview.error());
    }
    const auto show = [](const QString &title, const QStringList &lines) {
        if (!lines.isEmpty()) {
            out() << title << u"\n  "_s << lines.join(u"\n  "_s) << u"\n"_s;
        }
    };
    show(i18n("Taken over:"), preview->taken);
    show(i18n("Becomes something else:"), preview->changed);
    show(i18n("Left out:"), preview->leftOut);
    out().flush();
    if (parsed.isSet(u"show"_s)) {
        return Exit::Success;
    }
    const VmImport::Request request{file,
                                    parsed.positional.value(1, preview->name),
                                    parsed.value(u"location"_s),
                                    parsed.value(u"accel"_s) == u"tcg"_s ? Accel::Tcg : Accel::Kvm,
                                    parsed.isSet(u"keep-addresses"_s)};
    if (request.keepAddresses && !preview->isGroup) {
        return reportError(Error{ErrorCode::Usage, i18n("--keep-addresses is for a file with a group."), {}});
    }
    const Result<QString> folder = VmImport::run(request, terminalProgress(i18n("Importing")));
    if (!folder) {
        return reportError(folder.error());
    }
    if (preview->isGroup) {
        out() << i18n("Imported the group %1. See: plasma-vm group list", request.name) << u"\n"_s;
        out().flush();
        return Exit::Success;
    }
    out() << i18n("Imported %1 in %2", QFileInfo(*folder).fileName(), *folder) << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int runRename(const Parsed &parsed)
{
    const Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    const Result<KnownVm> vm = findReadableVm(*world, parsed.positional.at(0));
    if (!vm) {
        return reportError(vm.error());
    }
    const QString newName = parsed.positional.at(1);
    const Result<QString> folder = VmManager::rename(*vm, newName);
    if (!folder) {
        return reportError(folder.error());
    }
    if (*folder != vm->folder) {
        out() << i18n("Renamed %1 to %2; its folder is now %3", vm->validConfig().name, newName, *folder) << u"\n"_s;
    } else {
        out() << i18n("Renamed %1 to %2. The folder %3 keeps its name.", vm->validConfig().name, newName, vm->folder) << u"\n"_s;
    }
    out().flush();
    return Exit::Success;
}

/// Such as smbios-serial and smbios-board-serial.
QString settingName(const SmbiosField &field)
{
    return u"smbios-"_s + (field.group.isEmpty() ? QString() : field.group + u'-') + field.key;
}

QStringList smbiosNames()
{
    QStringList names;
    const auto allFields = smbiosFields();
    for (const SmbiosField &field : allFields) {
        names.append(settingName(field));
    }
    return names;
}

/// "all", "none" or names with a comma in between (ADV-13).
Status setHypervFunctions(VmConfig &config, const QString &value)
{
    const Result<QemuInfo> qemu = QemuProbe::cached(Paths::qemuBinary());
    const QStringList present = qemu ? qemu->hypervFunctions : QStringList();
    QStringList wanted = value == u"none"_s ? QStringList() : value.split(u',');
    QStringList known;
    QStringList chosen;
    const auto allFunctions = Hardware::hypervFunctions();
    for (const Hardware::HypervFunction &function : allFunctions) {
        known.append(function.name);
        const bool isNamed = wanted.removeAll(function.name) + wanted.removeAll(function.name.sliced(3)) > 0;
        // Not those that take something else away.
        if (isNamed || (value == u"all"_s && present.contains(function.name) && !function.preventsState)) {
            chosen.append(function.name);
        }
    }
    if (value == u"all"_s) {
        if (chosen.isEmpty()) {
            return fail(ErrorCode::Preflight, i18n("QEMU did not say which functions of Hyper-V this computer has. That needs KVM."));
        }
    } else if (!wanted.isEmpty()) {
        return fail(ErrorCode::Usage, i18n("%1 is not one of: all, none, %2.", wanted.constFirst(), known.join(u", "_s)));
    }
    config.cpu.hypervFunctions = chosen;
    config.cpu.hyperv = config.cpu.hyperv || !chosen.isEmpty();
    return {};
}

QString settingNames()
{
    return u"cpus, sockets, cores, threads, numa, cpus-in-use, memory, max-memory, description, os, autostart, shutdown-timeout, pause-at-sleep, auto-snapshots, keep-snapshots, machine, machine-version, firmware, secure-boot, tpm, cpu, clock, hyperv, video, screens, 3d, 3d-card, sound, sound-output, usb, tablet, balloon, rng, agent, qemu-agent, microphone, start-order, start-delay, protected, cpu-functions, cpu-limit, host-cpus, iommu, watchdog, generation-id, parallel-port, hyperv-functions, spice, vsock, shared-memory, smartcard, smartcard-certificates, "_s
        + smbiosNames().join(u", "_s) + u", smbios-texts"_s;
}

Status setChipset(const KnownVm &vm, VmConfig &config, const QString &value)
{
    const Result<Chipset> chipset = parseChoice(value, QList{Chipset::Q35, Chipset::I440fx});
    if (!chipset) {
        return fail(chipset.error());
    }
    const Result<QemuInfo> qemu = QemuProbe::cached(Paths::qemuBinary());
    if (!qemu) {
        return fail(qemu.error());
    }
    if (isRunningFromFolder(vm)) {
        return fail(ErrorCode::WrongState, i18n("%1 is running. Stop it first.", config.name));
    }
    return *chipset == config.machine.chipset ? Status{} : Allocator::changeChipset(config, *chipset, qemu->newestMachine(*chipset));
}

Status setFirmware(const KnownVm &vm, VmConfig &config, const QString &key, const QString &value)
{
    Firmware firmware = Firmware::Uefi;
    // Secure Boot is what a system that is installed with UEFI usually expects.
    bool secureBoot = config.uefi ? config.uefi->secureBoot : config.machine.chipset == Chipset::Q35;
    if (key == u"firmware"_s) {
        const Result<Firmware> chosen = parseChoice(value, QList{Firmware::Bios, Firmware::Uefi});
        if (!chosen) {
            return fail(chosen.error());
        }
        firmware = *chosen;
    } else {
        const Result<bool> enabled = parseBool(value);
        if (!enabled) {
            return fail(enabled.error());
        }
        if (!config.uefi) {
            return fail(ErrorCode::Usage, i18n("Secure Boot needs UEFI: plasma-vm set %1 firmware uefi", config.name));
        }
        secureBoot = *enabled;
    }
    if (isRunningFromFolder(vm)) {
        return fail(ErrorCode::WrongState, i18n("%1 is running. Stop it first.", config.name));
    }
    return VmManager::setFirmware(config, vm.folder, firmware, secureBoot);
}

Status setTpm(const Parsed &parsed, VmConfig &config, const QString &value)
{
    const Result<bool> enabled = parseBool(value);
    if (!enabled) {
        return fail(enabled.error());
    }
    if (config.tpm.enabled && !*enabled
        && confirm(parsed, i18n("Remove the TPM of %1? A disk that is encrypted with BitLocker then needs its recovery key.", config.name)) != Exit::Success) {
        return fail(ErrorCode::Usage, i18n("Nothing was changed."));
    }
    config.tpm.enabled = *enabled;
    return {};
}

template<typename E>
Status assignChoice(const QString &value, const QList<E> &choices, E &target)
{
    const Result<E> choice = parseChoice(value, choices);
    if (!choice) {
        return fail(choice.error());
    }
    target = *choice;
    return {};
}

/// What can change while the VM runs (PLUG-7, PLUG-8); "off" for a VM where it cannot.
Status setGrowth(VmConfig &config, const QString &key, const QString &value)
{
    const bool off = value == u"off"_s;
    if (key == u"max-memory"_s) {
        const Result<qint64> bytes = off ? Result<qint64>(0) : parseSize(value, u'M');
        if (!bytes) {
            return fail(bytes.error());
        }
        config.memory.maximumMiB = *bytes / (1024LL * 1024);
        return {};
    }
    bool ok = off;
    const int number = off ? 0 : value.toInt(&ok);
    if (!ok || (!off && number < 1)) {
        return fail(ErrorCode::Usage, i18n("cpus-in-use needs a number, or \"off\"."));
    }
    config.cpu.inUse = number;
    return {};
}

/// The settings of the page Advanced (ADV-11). No value: @p key is not one of them.
std::optional<Status> setSpecialist(VmConfig &config, const QString &key, const QString &value)
{
    if (key == u"cpu-functions"_s) {
        const Result<QemuInfo> qemu = QemuProbe::cached(Paths::qemuBinary());
        const Result<QList<CpuFeature>> features =
            value == u"none"_s ? Result<QList<CpuFeature>>(QList<CpuFeature>()) : Processor::parseFunctions(value, qemu ? qemu->cpuFunctions : QStringList());
        if (!features) {
            return fail(features.error());
        }
        config.cpu.features = *features;
        return Status{};
    }
    if (key == u"cpu-limit"_s) {
        const Result<int> percent = value == u"off"_s ? Result<int>(0) : Processor::parseLimit(value);
        if (!percent) {
            return fail(percent.error());
        }
        config.hostShare.limitPercent = *percent;
        return Status{};
    }
    if (key == u"hyperv-functions"_s) {
        return setHypervFunctions(config, value);
    }
    if (key == u"parallel-port"_s) {
        const Result<bool> enabled = parseBool(value);
        if (!enabled) {
            return fail(enabled.error());
        }
        config.parallelPort = *enabled;
        return Status{};
    }
    if (key == u"smbios-texts"_s) {
        config.smbios.texts = value.split(u'\n', Qt::SkipEmptyParts);
        return Status{};
    }
    if (key == u"host-cpus"_s) {
        config.hostShare.cpus = value == u"all"_s ? QList<int>() : Processor::parseList(value);
        if (config.hostShare.cpus.isEmpty() && value != u"all"_s) {
            return fail(ErrorCode::Usage, i18n("host-cpus needs processor numbers such as 0-3,8, or \"all\"."));
        }
        return Status{};
    }
    if (key == u"iommu"_s) {
        return assignChoice(value, {Iommu::None, Iommu::Intel, Iommu::Virtio}, config.machine.iommu);
    }
    if (key == u"watchdog"_s) {
        if (value == u"off"_s) {
            return Allocator::setWatchdog(config, false, config.watchdog.action);
        }
        const Result<WatchdogAction> action =
            parseChoice(value, QList{WatchdogAction::Reset, WatchdogAction::PowerOff, WatchdogAction::Pause, WatchdogAction::Report});
        return action ? Allocator::setWatchdog(config, true, *action) : Status(fail(action.error()));
    }
    if (key == u"generation-id"_s) {
        const Result<bool> enabled = parseBool(value);
        if (!enabled) {
            return fail(enabled.error());
        }
        if (*enabled != config.machine.generationId.has_value()) {
            config.machine.generationId = *enabled ? std::optional(QUuid::createUuid()) : std::nullopt;
        }
        return Status{};
    }
    const auto allFields = smbiosFields();
    for (const SmbiosField &field : allFields) {
        if (key == settingName(field)) {
            field.text(config.smbios) = value;
            return Status{};
        }
    }
    return std::nullopt;
}

/// "on" keeps the number that the VM has, unless another VM has it too.
Status setVsock(const KnownVm &vm, VmConfig &config, const QString &value)
{
    bool isNumber = false;
    if (const qint64 number = value.toLongLong(&isNumber); isNumber) {
        return Allocator::setVsock(config, number);
    }
    const Result<bool> enabled = parseBool(value);
    if (!enabled || !*enabled) {
        return enabled ? Allocator::setVsock(config, 0) : fail(enabled.error());
    }
    const Result<Inventory> inventory = Inventory::load();
    if (!inventory) {
        return fail(inventory.error());
    }
    QSet<qint64> taken;
    for (const KnownVm &other : inventory->discovery.vms) {
        if (other.config && other.folder != vm.folder) {
            taken.insert(other.config->vsock.number);
        }
    }
    const qint64 present = config.vsock.number;
    return Allocator::setVsock(config, present != 0 && !taken.contains(present) ? present : Allocator::freeVsockNumber(taken));
}

/// The ways out of the VM (CLI-31). No value: @p key is not one of them.
std::optional<Status> setLink(const KnownVm &vm, VmConfig &config, const QString &key, const QString &value)
{
    if (key == u"spice"_s) {
        const Result<bool> enabled = parseBool(value);
        if (!enabled) {
            return fail(enabled.error());
        }
        config.spiceScreen = *enabled;
        return Status{};
    }
    if (key == u"vsock"_s) {
        return setVsock(vm, config, value);
    }
    if (key == u"shared-memory"_s) {
        if (value == u"off"_s) {
            return Allocator::setMemoryBlock(config, {}, 0);
        }
        bool ok = false;
        const QStringList parts = value.split(u':');
        const int sizeMiB = parts.value(1).toInt(&ok);
        if (parts.size() != 2 || parts.constFirst().isEmpty() || !ok) {
            return fail(ErrorCode::Usage, i18n("shared-memory needs \"off\", or a name and a size in MiB such as lab:64."));
        }
        return Allocator::setMemoryBlock(config, parts.constFirst(), sizeMiB);
    }
    if (key == u"smartcard"_s) {
        SmartcardConfig card;
        if (value == u"reader"_s) {
            card.source = CardSource::Reader;
        } else if (value != u"off"_s) {
            card = {CardSource::Certificates, QDir::cleanPath(QDir::current().absoluteFilePath(value)), config.smartcard.certificates};
            if (card.certificates.isEmpty()) {
                card.certificates = Hardware::usualCertificates();
            }
        }
        return Allocator::setSmartcard(config, card);
    }
    if (key == u"smartcard-certificates"_s) {
        if (config.smartcard.source != CardSource::Certificates) {
            return fail(ErrorCode::Usage, i18n("Set smartcard to the folder with the certificates first."));
        }
        config.smartcard.certificates = value.split(u',');
        return Status{};
    }
    return std::nullopt;
}

/// The settings that format 3 added (CLI-11). No value: @p key is not one of them.
std::optional<Status> setHardware(const Parsed &parsed, const KnownVm &vm, VmConfig &config, const QString &key, const QString &value)
{
    if (key == u"machine"_s) {
        return setChipset(vm, config, value);
    }
    if (key == u"firmware"_s || key == u"secure-boot"_s) {
        return setFirmware(vm, config, key, value);
    }
    if (key == u"tpm"_s) {
        return setTpm(parsed, config, value);
    }
    if (key == u"cpu"_s) {
        return assignChoice(value, Hardware::cpuModels(config.machine.accel), config.cpu.model);
    }
    if (std::optional<Status> link = setLink(vm, config, key, value)) {
        return link;
    }
    if (key == u"clock"_s) {
        return assignChoice(value, {ClockBase::Utc, ClockBase::LocalTime}, config.machine.clock);
    }
    if (key == u"usb"_s) {
        const Result<UsbController> controller = parseChoice(value, Hardware::usbControllers());
        return controller ? Allocator::setUsbController(config, *controller) : Status(fail(controller.error()));
    }
    if (key == u"sound-output"_s) {
        const Status changed = assignChoice(value, {SoundOutput::Off, SoundOutput::PipeWire}, config.sound.output);
        config.sound.microphone = config.sound.microphone && config.sound.output == SoundOutput::PipeWire;
        return changed;
    }
    if (key == u"sound"_s) {
        const Result<SoundModel> model = parseChoice(value, Hardware::soundModels(config.machine.chipset));
        return model ? Allocator::setSoundModel(config, *model) : Status(fail(model.error()));
    }
    if (key == u"balloon"_s || key == u"rng"_s || key == u"protected"_s || key == u"pause-at-sleep"_s) {
        const Result<bool> enabled = parseBool(value);
        if (!enabled) {
            return fail(enabled.error());
        }
        if (key == u"protected"_s) {
            config.lifecycle.isProtected = *enabled;
            return Status{};
        }
        if (key == u"pause-at-sleep"_s) {
            config.lifecycle.pauseAtSleep = *enabled;
            return Status{};
        }
        return key == u"rng"_s ? Allocator::setRng(config, *enabled) : Allocator::setBalloon(config, *enabled);
    }
    if (key == u"agent"_s || key == u"qemu-agent"_s || key == u"microphone"_s) {
        const Result<bool> enabled = parseBool(value);
        if (!enabled) {
            return fail(enabled.error());
        }
        if (key == u"microphone"_s) {
            config.sound.microphone = *enabled;
            return Status{};
        }
        const GuestAgentConfig agents = config.agents;
        return key == u"agent"_s ? Allocator::setGuestAgents(config, *enabled, agents.qemu) : Allocator::setGuestAgents(config, agents.spice, *enabled);
    }
    if (key == u"auto-snapshots"_s) {
        return assignChoice(value,
                            {SnapshotSchedule::Off, SnapshotSchedule::Start, SnapshotSchedule::Hour, SnapshotSchedule::Day, SnapshotSchedule::Week},
                            config.lifecycle.autoSnapshots.schedule);
    }
    if (key == u"keep-snapshots"_s) {
        bool ok = false;
        config.lifecycle.autoSnapshots.keep = value.toInt(&ok);
        return ok ? Status{} : fail(ErrorCode::Usage, i18n("%1 needs a number.", key));
    }
    if (key == u"start-order"_s || key == u"start-delay"_s) {
        bool ok = false;
        const int number = value.toInt(&ok);
        if (!ok) {
            return fail(ErrorCode::Usage, i18n("%1 needs a number.", key));
        }
        (key == u"start-order"_s ? config.lifecycle.startOrder : config.lifecycle.startDelaySec) = number;
        return Status{};
    }
    if (key == u"hyperv"_s) {
        const Result<bool> enabled = parseBool(value);
        if (!enabled) {
            return fail(enabled.error());
        }
        config.cpu.hyperv = *enabled;
        if (!*enabled) {
            config.cpu.hypervFunctions.clear();
        }
        return Status{};
    }
    return setSpecialist(config, key, value);
}

int runSet(const Parsed &parsed)
{
    const Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    const Result<KnownVm> vm = findReadableVm(*world, parsed.positional.at(0));
    if (!vm) {
        return reportError(vm.error());
    }
    const QString key = parsed.positional.at(1);
    const QString value = parsed.positional.at(2);
    VmConfig config = vm->validConfig();

    if (key == u"cpus"_s) {
        bool ok = false;
        const int cpus = value.toInt(&ok);
        if (!ok) {
            return reportError(Error{ErrorCode::Usage, i18n("cpus needs a number."), {}});
        }
        config.cpu.sockets = 1;
        config.cpu.cores = cpus;
        config.cpu.threads = 1;
    } else if (key == u"sockets"_s || key == u"cores"_s || key == u"threads"_s) {
        bool ok = false;
        const int number = value.toInt(&ok);
        if (!ok) {
            return reportError(Error{ErrorCode::Usage, i18n("%1 needs a number.", key), {}});
        }
        (key == u"sockets"_s ? config.cpu.sockets : key == u"cores"_s ? config.cpu.cores : config.cpu.threads) = number;
    } else if (key == u"numa"_s) {
        const Result<bool> enabled = parseBool(value);
        if (!enabled) {
            return reportError(enabled.error());
        }
        config.cpu.numa = *enabled;
    } else if (key == u"memory"_s) {
        const Result<qint64> bytes = parseSize(value, u'M');
        if (!bytes) {
            return reportError(bytes.error());
        }
        config.memory.sizeMiB = *bytes / (1024LL * 1024);
    } else if (key == u"cpus-in-use"_s || key == u"max-memory"_s) {
        if (const Status changed = setGrowth(config, key, value); !changed) {
            return reportError(changed.error());
        }
    } else if (key == u"description"_s) {
        config.description = value;
    } else if (key == u"os"_s) {
        config.os = value;
    } else if (key == u"autostart"_s) {
        const Result<bool> enabled = parseBool(value);
        if (!enabled) {
            return reportError(enabled.error());
        }
        config.lifecycle.autostart = *enabled;
    } else if (key == u"shutdown-timeout"_s) {
        bool ok = false;
        const int seconds = value.toInt(&ok);
        if (!ok) {
            return reportError(Error{ErrorCode::Usage, i18n("shutdown-timeout needs a number of seconds."), {}});
        }
        config.lifecycle.shutdownTimeoutSec = seconds;
    } else if (key == u"machine-version"_s) {
        // This changes the hardware the guest sees, so it is never done implicitly (CHK-4).
        const Result<QemuInfo> qemu = QemuProbe::cached(Paths::qemuBinary());
        if (!qemu) {
            return reportError(qemu.error());
        }
        const QString version = value == u"latest"_s ? qemu->newestMachine(config.machine.chipset) : value;
        if (!qemu->hasMachine(version)) {
            return reportError(Error{ErrorCode::Usage, i18n("The installed QEMU does not offer the machine type \"%1\".", version), {}});
        }
        if (isRunningFromFolder(*vm)) {
            return reportError(Error{ErrorCode::WrongState, i18n("%1 is running. Stop it before changing its machine version.", config.name), {}});
        }
        config.machine.version = version;
    } else if (key == u"video"_s) {
        const Result<VideoModel> video = parseChoice(value, Hardware::videoModels());
        if (!video) {
            return reportError(video.error());
        }
        config.video.model = *video;
    } else if (key == u"screens"_s) {
        bool ok = false;
        const int screens = value.toInt(&ok);
        if (!ok || screens < 1 || screens > Limits::MaxScreens) {
            return reportError(Error{ErrorCode::Usage, i18n("The number of screens must be between 1 and %1.", Limits::MaxScreens), {}});
        }
        config.video.screens = screens;
    } else if (key == u"3d"_s) {
        const Result<bool> enabled = parseBool(value);
        if (!enabled) {
            return reportError(enabled.error());
        }
        config.video.acceleration = *enabled;
    } else if (key == u"3d-card"_s) {
        const QList<HostCards::Renderer> renderers = HostCards::renderers(HostUse::thisComputer());
        const auto card = std::ranges::find_if(renderers, [&value](const HostCards::Renderer &renderer) {
            return value == renderer.address || value == HostCards::shortAddress(renderer.address);
        });
        if (value != u"auto"_s && card == renderers.end()) {
            return reportError(Error{ErrorCode::NotFound, i18n("There is no graphics card %1 that can draw. To see them: plasma-vm card list", value), {}});
        }
        config.video.renderCard = value == u"auto"_s ? QString() : card->address;
    } else if (key == u"tablet"_s) {
        const Result<bool> enabled = parseBool(value);
        if (!enabled) {
            return reportError(enabled.error());
        }
        config.input.tablet = *enabled;
    } else if (const std::optional<Status> changed = setHardware(parsed, *vm, config, key, value)) {
        if (!*changed) {
            return reportError(changed->error());
        }
    } else {
        return reportError(Error{ErrorCode::Usage, i18n("\"%1\" is not a setting. Settings: %2", key, settingNames()), {}});
    }

    // What the user sets here is agreed to.
    if (const Status agreed = LocalAccess::agreeToAdded(vm->folder, vm->validConfig(), config); !agreed) {
        return reportError(agreed.error());
    }
    if (const Status saved = VmStore::save(vm->folder, config); !saved) {
        return reportError(saved.error());
    }
    const QStringList warnings = HostCheck::warnings(config, std::nullopt);
    for (const QString &warning : warnings) {
        out() << i18n("Warning: %1", warning) << u"\n"_s;
    }
    out() << i18n("Saved.") << u"\n"_s;
    if (key == u"auto-snapshots"_s) {
        const Result<World> now = loadWorld();
        const Status fitted = now ? AutoSnapshots::fitTimer(now->discovery.vms) : Status(fail(now.error()));
        if (!fitted) {
            return reportError(fitted.error());
        }
    }
    applyToRunning(*vm, config);
    out().flush();
    return Exit::Success;
}

int runUefiReset(const Parsed &parsed)
{
    const Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    const Result<KnownVm> vm = findReadableVm(*world, parsed.positional.at(0));
    if (!vm) {
        return reportError(vm.error());
    }
    if (!vm->validConfig().uefi) {
        return reportError(Error{ErrorCode::WrongState, i18n("%1 has no UEFI firmware.", vm->validConfig().name), {}});
    }
    const QString question = i18n("Reset the UEFI settings of %1? The boot entries that an installed system made are gone then.", vm->validConfig().name);
    if (const int answer = confirm(parsed, question); answer != Exit::Success) {
        return answer;
    }
    const Result<QString> backup = VmManager::resetUefi(*vm);
    if (!backup) {
        return reportError(backup.error());
    }
    out() << i18n("The UEFI settings of %1 are new.", vm->validConfig().name) << u"\n"_s;
    if (!backup->isEmpty()) {
        out() << i18n("The old ones are in %1", *backup) << u"\n"_s;
    }
    out().flush();
    return Exit::Success;
}

int runNewIdentity(const Parsed &parsed)
{
    const Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    const Result<KnownVm> vm = findReadableVm(*world, parsed.positional.at(0));
    if (!vm) {
        return reportError(vm.error());
    }
    const Result<VmConfig> config = VmManager::newIdentity(*vm, parsed.value(u"name"_s));
    if (!config) {
        return reportError(config.error());
    }
    out() << i18n("%1 now has a new identity (%2) and new MAC addresses.", config->name, Paths::uuidText(config->uuid)) << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int runConfigShow(const Parsed &parsed)
{
    const Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    const Result<KnownVm> vm = findReadableVm(*world, parsed.positional.at(0));
    if (!vm) {
        return reportError(vm.error());
    }
    out() << QString::fromUtf8(vm->validConfig().toJson());
    out().flush();
    return Exit::Success;
}

int runConfigValidate(const Parsed &parsed)
{
    QString path = parsed.positional.at(0);
    if (QFileInfo(path).isDir()) {
        path = VmStore::configPath(path);
    }
    const Result<QByteArray> data = readFileLimited(path, MaxConfigBytes);
    if (!data) {
        return reportError(data.error());
    }
    const Result<VmConfig> config = VmConfig::fromJson(*data);
    if (!config) {
        return reportError(config.error());
    }
    out() << i18n("%1 is valid (virtual machine %2, format version %3).", path, config->name, config->formatVersion) << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int runConfigEdit(const Parsed &parsed)
{
    const Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    const Result<KnownVm> vm = findReadableVm(*world, parsed.positional.at(0));
    if (!vm) {
        return reportError(vm.error());
    }
    QString editor = qEnvironmentVariable("VISUAL");
    if (editor.isEmpty()) {
        editor = qEnvironmentVariable("EDITOR");
    }
    if (editor.isEmpty()) {
        editor = u"nano"_s;
    }

    // The copy is edited outside the VM folder, so a half-finished edit never becomes
    // the configuration.
    QTemporaryDir workDir;
    if (!workDir.isValid()) {
        return reportError(Error{ErrorCode::Io, i18n("Cannot create a temporary folder."), {}});
    }
    const QString copy = workDir.filePath(u"vm.json"_s);
    if (const Status written = writeFileAtomic(copy, vm->validConfig().toJson()); !written) {
        return reportError(written.error());
    }

    for (;;) {
        QProcess process;
        process.setProcessChannelMode(QProcess::ForwardedChannels);
        process.setInputChannelMode(QProcess::ForwardedInputChannel);
        // The editor setting may carry arguments, as is customary for these variables.
        QStringList command = QProcess::splitCommand(editor);
        if (command.isEmpty()) {
            return reportError(Error{ErrorCode::Usage, i18n("The EDITOR setting is empty."), {}});
        }
        const QString program = command.takeFirst();
        process.start(program, command << copy);
        if (!process.waitForStarted(10000)) {
            return reportError(Error{ErrorCode::Failure, i18n("Cannot run the editor \"%1\". Set EDITOR to the editor you want.", program), {}});
        }
        process.waitForFinished(-1);

        const Result<QByteArray> data = readFileLimited(copy, MaxConfigBytes);
        if (!data) {
            return reportError(data.error());
        }
        if (*data == vm->validConfig().toJson()) {
            out() << i18n("Nothing was changed.") << u"\n"_s;
            out().flush();
            return Exit::Success;
        }
        Result<VmConfig> edited = VmConfig::fromJson(*data);
        Error problem;
        if (!edited) {
            problem = edited.error();
        } else if (edited->uuid != vm->validConfig().uuid || edited->name != vm->validConfig().name) {
            problem = Error{ErrorCode::Usage, i18n("The name and the identity cannot be changed here. Use: plasma-vm rename, plasma-vm new-identity"), {}};
        } else {
            // The revision is managed by the application, whatever the file says.
            edited->revision = vm->validConfig().revision;
            if (const Status agreed = LocalAccess::agreeToAdded(vm->folder, vm->validConfig(), *edited); !agreed) {
                return reportError(agreed.error());
            }
            if (const Status saved = VmStore::save(vm->folder, *edited); !saved) {
                return reportError(saved.error());
            }
            out() << i18n("Saved.") << u"\n"_s;
            applyToRunning(*vm, *edited);
            out().flush();
            return Exit::Success;
        }

        err() << u"plasma-vm: "_s << problem.fullText() << u"\n"_s;
        err().flush();
        Parsed ask;
        if (confirm(ask, i18n("Edit again?")) != Exit::Success) {
            return exitCodeFor(problem.code);
        }
    }
}

} // namespace

QList<CommandSpec> vmCommands()
{
    return {
        CommandSpec{{u"list"_s}, {}, 0, 0, i18n("List the known virtual machines with their state."), {jsonOption()}, runList},
        CommandSpec{{u"status"_s},
                    u"<vm>"_s,
                    1,
                    1,
                    i18n("Show the state of a virtual machine, how its last run ended, and warnings."),
                    {jsonOption()},
                    runStatus},
        CommandSpec{
            {u"create"_s},
            u"<name>"_s,
            1,
            1,
            i18n("Create a virtual machine."),
            QList<OptionSpec>{
                OptionSpec{u"disk"_s, u"size"_s, i18n("Create a first disk of this size, such as 20G.")},
                OptionSpec{u"encrypt"_s, {}, i18n("Encrypt the disk with a password. Nobody can read it without that password.")},
                OptionSpec{u"image"_s, u"file"_s, i18n("Use an existing qcow2 or raw image as the first disk. The file is used in place.")},
                OptionSpec{u"import"_s,
                           u"file"_s,
                           i18n("Copy this VDI, VMDK, VHD, VHDX, qcow2 or raw image into the first disk. The file itself is not changed.")},
                OptionSpec{u"import-format"_s, u"format"_s, i18n("With --import: the format, when it is not recognised (such as raw).")},
                OptionSpec{u"iso"_s,
                           u"file"_s,
                           i18n("Put this ISO file in a CD drive to install from. A disk of the recommended size is created unless another is given.")},
                OptionSpec{u"drivers-iso"_s,
                           u"file"_s,
                           i18n("For Microsoft Windows: put this ISO file with the virtio drivers in a second CD drive. From Microsoft Windows 10 on, the disk "
                                "and the network "
                                "card then use virtio.")},
                OptionSpec{u"machine"_s, u"chipset"_s, i18n("q35 or i440fx (this and the next options: default for the operating system).")},
                OptionSpec{u"firmware"_s, u"type"_s, i18n("bios or uefi.")},
                OptionSpec{u"secure-boot"_s, u"on|off"_s, i18n("Secure Boot, with UEFI.")},
                OptionSpec{u"tpm"_s, u"on|off"_s, i18n("A TPM 2.0.")},
                OptionSpec{u"cpu"_s,
                           u"model"_s,
                           i18n("host, max, or a model of QEMU such as Skylake-Client-noTSX-IBRS, EPYC-Rome, core2duo or 486. A wrong name shows them all.")},
                OptionSpec{u"clock"_s, u"base"_s, i18n("Clock of the machine: utc, or localtime for Microsoft Windows.")},
                OptionSpec{u"disk-bus"_s,
                           u"connection"_s,
                           i18n("Connection of the disk: virtio-blk, virtio-scsi, sata, nvme, ide, lsi-sas, lsi53c895a, megasas, pvscsi or usb.")},
                OptionSpec{u"nic-model"_s,
                           u"model"_s,
                           i18n("Network card: virtio-net, e1000e, e1000, igb, i82559, rtl8139, pcnet, tulip, vmxnet3, ne2000 or ne2000-pci.")},
                OptionSpec{u"sound"_s, u"model"_s, i18n("Sound card: none, hda, ac97, es1370, sb16, adlib or gus.")},
                OptionSpec{u"sound-output"_s, u"output"_s, i18n("off (default) or pipewire.")},
                OptionSpec{u"cpus"_s, u"number"_s, i18n("Number of processors (default: recommended for the operating system, otherwise 2).")},
                OptionSpec{u"sockets"_s, u"number"_s, i18n("Number of processor sockets, in place of --cpus (default: 1).")},
                OptionSpec{u"cores"_s, u"number"_s, i18n("Number of cores for each socket, in place of --cpus.")},
                OptionSpec{u"memory"_s, u"size"_s, i18n("Memory, such as 4G or 2048M (default: recommended for the operating system, otherwise 2G).")},
                OptionSpec{u"nic"_s, u"type"_s, i18n("Network card: passt for NAT (default), bridge, internal or none.")},
                OptionSpec{u"nics"_s,
                           u"number"_s,
                           i18n("Number of network cards. Those after the first are on the internal network \"internal\" (default: 1, or more for a router).")},
                OptionSpec{u"bridge"_s, u"name"_s, i18n("Connect the network card to this bridge of the computer.")},
                OptionSpec{u"network"_s, u"name"_s, i18n("Connect the network card to the internal network with this name.")},
                OptionSpec{u"host-interface"_s, u"name"_s, i18n("With --network: the TAP interface with which this computer takes part in the network.")},
                OptionSpec{u"vlan"_s, u"number"_s, i18n("With --network: the VLAN of the card. Without it the card gets all frames, tagged ones included.")},
                OptionSpec{u"location"_s, u"folder"_s, i18n("VM location to create it in (default: the first known location).")},
                OptionSpec{u"os"_s, u"id"_s, i18n("Operating system, such as debian13; it decides the defaults. See: plasma-vm os list")},
                OptionSpec{u"video"_s, u"model"_s, i18n("Display adapter: vga, virtio, qxl or cirrus.")},
                OptionSpec{u"description"_s, u"text"_s, i18n("Free description.")},
                OptionSpec{u"accel"_s, u"type"_s, i18n("kvm (default) or tcg for full emulation without KVM.")},
            } + unattendedOptions(),
            runCreate},
        CommandSpec{{u"delete"_s},
                    u"<vm>"_s,
                    1,
                    1,
                    i18n("Delete a stopped virtual machine. Images outside its folder are never deleted."),
                    {OptionSpec{u"keep-disks"_s, {}, i18n("Keep the disk images inside the folder.")}, yesOption()},
                    runDelete},
        CommandSpec{{u"clone"_s},
                    u"<vm> <name>"_s,
                    2,
                    2,
                    i18n("Make a copy of a stopped virtual machine, with its own name and addresses."),
                    {OptionSpec{u"linked"_s, {}, i18n("Keep only the differences to the disks of the original, which then cannot be deleted.")},
                     OptionSpec{u"location"_s, u"folder"_s, i18n("Folder to create the folder of the clone in (default: that of the original).")},
                     yesOption()},
                    runClone},
        CommandSpec{{u"export"_s},
                    u"<vm> <file>"_s,
                    2,
                    2,
                    i18n("Write a stopped virtual machine with its settings and disks to one file."),
                    {yesOption()},
                    runExport},
        CommandSpec{
            {u"import"_s},
            u"<file> [<name>]"_s,
            1,
            2,
            i18n("Make a virtual machine from an exported file, a .vbox file of VirtualBox, a .vmx file of VMware, the folder of an export of Hyper-V or the "
                 ".vmcx or .xml file in it, or an OVF or OVA file. A file with a group makes all its virtual machines, and the name is that of the group."),
            {OptionSpec{u"keep-addresses"_s, {}, i18n("The network cards of a group keep their MAC addresses.")},
             OptionSpec{u"show"_s, {}, i18n("Only show what would be taken over.")},
             OptionSpec{u"accel"_s, u"type"_s, i18n("kvm (default) or tcg for full emulation without KVM.")},
             OptionSpec{u"location"_s, u"folder"_s, i18n("Folder to create its folder in (default: the first location).")}},
            runImport},
        CommandSpec{{u"rename"_s}, u"<vm> <new-name>"_s, 2, 2, i18n("Rename a stopped virtual machine."), {}, runRename},
        CommandSpec{{u"set"_s}, u"<vm> <setting> <value>"_s, 3, 3, i18n("Change a setting: %1.", settingNames()), {yesOption()}, runSet},
        CommandSpec{{u"uefi"_s, u"reset"_s},
                    u"<vm>"_s,
                    1,
                    1,
                    i18n("Give a stopped virtual machine new UEFI settings, with the usual Secure Boot keys. The old ones are kept in a file."),
                    {yesOption()},
                    runUefiReset},
        CommandSpec{{u"new-identity"_s},
                    u"<vm-or-folder>"_s,
                    1,
                    1,
                    i18n("Give a copied virtual machine its own identity and MAC addresses."),
                    {OptionSpec{u"name"_s, u"name"_s, i18n("New name for it.")}},
                    runNewIdentity},
        CommandSpec{{u"config"_s, u"show"_s}, u"<vm>"_s, 1, 1, i18n("Print the configuration file."), {}, runConfigShow},
        CommandSpec{{u"config"_s, u"validate"_s}, u"<file-or-folder>"_s, 1, 1, i18n("Check a configuration file."), {}, runConfigValidate},
        CommandSpec{{u"config"_s, u"edit"_s},
                    u"<vm>"_s,
                    1,
                    1,
                    i18n("Edit the configuration in your editor; it is checked before it is saved."),
                    {},
                    runConfigEdit},
    };
}

} // namespace PlasmaVm::Cli
