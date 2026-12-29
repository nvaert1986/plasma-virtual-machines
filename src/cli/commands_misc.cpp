// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Host checks, version, and the commands the application runs itself.

#include "common.h"
#include "manpage.h"

#include "config/vmconfig.h"
#include "host/hostcheck.h"
#include "host/qemuprobe.h"
#include "lifecycle/capture.h"
#include "lifecycle/krunner.h"
#include "lifecycle/sleepguard.h"
#include "lifecycle/usbcontrol.h"
#include "lifecycle/vmcontrol.h"
#include "osinfo/oslist.h"
#include "profile/profile.h"
#include "pvm_version.h"
#include "snapshot/autosnapshots.h"
#include "unattended/windowsmedia.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Cli
{

namespace
{

int runDoctor(const Parsed &parsed)
{
    const QList<CheckResult> checks = HostCheck::runAll();
    const bool errors = HostCheck::hasErrors(checks);
    if (parsed.json()) {
        QJsonArray array;
        for (const CheckResult &check : checks) {
            array.append(QJsonObject{
                {u"id"_s, check.id},
                {u"title"_s, check.title},
                {u"level"_s, HostCheck::levelName(check.level)},
                {u"message"_s, check.message},
                {u"fix"_s, check.fix},
            });
        }
        printJson(QJsonObject{{u"ok"_s, !errors}, {u"checks"_s, array}});
        return errors ? Exit::Preflight : Exit::Success;
    }
    for (const CheckResult &check : checks) {
        const QString tag = u'[' + HostCheck::levelName(check.level) + u']';
        out() << tag.leftJustified(10) << check.title << u": "_s << check.message << u"\n"_s;
        if (!check.fix.isEmpty()) {
            out() << QString(10, u' ') << i18n("To fix: %1", check.fix) << u"\n"_s;
        }
    }
    out() << u"\n"_s << (errors ? i18n("Some prerequisites are missing; see the errors above.") : i18n("This computer is ready to run virtual machines."))
          << u"\n"_s;
    out().flush();
    return errors ? Exit::Preflight : Exit::Success;
}

int runVersion(const Parsed &parsed)
{
    const QString tool = QStringLiteral(PVM_VERSION_STRING);
    QString qemu;
    if (const Result<QemuInfo> info = QemuProbe::cached(Paths::qemuBinary())) {
        qemu = info->version.toString();
    }
    if (parsed.json()) {
        printJson(QJsonObject{{u"version"_s, tool}, {u"formatVersion"_s, CurrentFormatVersion}, {u"qemu"_s, qemu}});
        return Exit::Success;
    }
    out() << u"plasma-vm "_s << tool << u"\n"_s << i18n("Configuration format: %1", CurrentFormatVersion) << u"\n"_s
          << i18n("QEMU: %1", qemu.isEmpty() ? i18n("not found") : qemu) << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int runUnitStop(const Parsed &parsed)
{
    return VmControl::unitStop(parsed.positional.at(0));
}

int runUnitCleanup(const Parsed &parsed)
{
    return VmControl::unitCleanup(parsed.positional.at(0));
}

int runUsbWatch(const Parsed &parsed)
{
    return UsbControl::watch(QUuid::fromString(parsed.positional.at(0)));
}

/// What the timer runs (ASN-3).
int runSnapshotsDue(const Parsed & /*parsed*/)
{
    const Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    const SignalsHeld held;
    AutoSnapshots::runDue(world->discovery.vms, QDateTime::currentDateTime());
    return Exit::Success;
}

int runSleepWatch(const Parsed &)
{
    return SleepGuard::watch();
}

int runKRunner(const Parsed &)
{
    return Runner::serve();
}

int runSleepPause(const Parsed &parsed)
{
    if (!parsed.positional.isEmpty()) {
        const QString wanted = parsed.positional.at(0);
        if (wanted != "on"_L1 && wanted != "off"_L1) {
            return reportError(Error{ErrorCode::Usage, i18n("This is \"on\" or \"off\"."), {}});
        }
        if (const Status changed = SleepGuard::setOn(wanted == "on"_L1); !changed) {
            return reportError(changed.error());
        }
    }
    out() << (SleepGuard::isOn() ? i18n("Virtual machines are paused while this computer sleeps.")
                                 : i18n("Virtual machines are not paused when this computer sleeps."))
          << u"\n"_s;
    return Exit::Success;
}

int runCapture(const Parsed &parsed)
{
    return Capture::watch(QUuid::fromString(parsed.positional.at(0)), parsed.positional.at(1));
}

int runCaptureEnd(const Parsed &parsed)
{
    Capture::finish(QUuid::fromString(parsed.positional.at(0)), parsed.positional.at(1));
    return Exit::Success;
}

int runMan(const Parsed &)
{
    out() << manPage();
    out().flush();
    return Exit::Success;
}

QJsonObject osToJson(const OsEntry &os)
{
    return QJsonObject{
        {u"id"_s, os.id},
        {u"name"_s, os.name},
        {u"vendor"_s, os.vendor},
        {u"memoryMiB"_s, os.memoryMiB},
        {u"cpus"_s, os.cpus},
        {u"diskBytes"_s, os.diskBytes},
    };
}

int runOsList(const Parsed &parsed)
{
    const QString filter = parsed.positional.value(0);
    QJsonArray array;
    QList<QStringList> rows{{i18nc("column", "ID"), i18nc("column", "NAME")}};
    const QList<OsEntry> entries = OsList::all();
    for (const OsEntry &os : entries) {
        if (os.id.contains(filter, Qt::CaseInsensitive) || os.name.contains(filter, Qt::CaseInsensitive)) {
            array.append(osToJson(os));
            rows.append({os.id, os.name});
        }
    }
    if (parsed.json()) {
        printJson(QJsonObject{{u"systems"_s, array}});
    } else {
        printTable(rows);
    }
    return Exit::Success;
}

int runOsShow(const Parsed &parsed)
{
    const QString id = parsed.positional.at(0);
    const std::optional<OsEntry> os = OsList::find(id);
    if (!os) {
        return reportError(Error{ErrorCode::NotFound, i18n("\"%1\" is not a known operating system. See: plasma-vm os list", id), {}});
    }
    const bool driversCd = parsed.isSet(u"drivers"_s);
    const HardwareProfile hardware = Profiles::hardware(*os, driversCd);
    const ResourceDefaults resources = Profiles::resources(*os);
    if (parsed.json()) {
        QJsonObject object = osToJson(*os);
        object.insert(u"memoryMiB"_s, resources.memoryMiB);
        object.insert(u"cpus"_s, resources.cpus);
        object.insert(u"diskBytes"_s, resources.diskBytes);
        object.insert(u"hardware"_s,
                      QJsonObject{
                          {u"chipset"_s, toString(hardware.chipset)},
                          {u"firmware"_s, toString(hardware.firmware)},
                          {u"secureBoot"_s, hardware.secureBoot},
                          {u"tpm"_s, hardware.tpm},
                          {u"clock"_s, toString(hardware.clock)},
                          {u"cpuModel"_s, toString(hardware.cpu)},
                          {u"hyperv"_s, hardware.hyperv},
                          {u"diskBus"_s, toString(hardware.disk)},
                          {u"nicModel"_s, toString(hardware.nic)},
                          {u"video"_s, toString(hardware.video)},
                          {u"sound"_s, toString(hardware.sound)},
                          {u"usbController"_s, toString(hardware.usbController)},
                          {u"floppies"_s, hardware.floppies},
                      });
        printJson(object);
        return Exit::Success;
    }
    QString firmware = Hardware::label(hardware.firmware);
    if (hardware.secureBoot) {
        firmware += i18n(", Secure Boot");
    }
    if (hardware.tpm) {
        firmware += i18n(", TPM 2.0");
    }
    printTable({
        {i18n("System"), os->name},
        {i18n("Machine"), Hardware::label(hardware.chipset)},
        {i18n("Firmware"), firmware},
        {i18n("Processors"), QString::number(resources.cpus) + u" ("_s + Hardware::label(hardware.cpu) + u')'},
        {i18n("Memory"), formatMemory(resources.memoryMiB)},
        {i18n("Disk"), i18nc("size and connection", "%1, %2", formatMemory(resources.diskBytes / (1024LL * 1024)), Hardware::label(hardware.disk))},
        {i18n("Network card"), Hardware::label(hardware.nic)},
        {i18n("Display"), Hardware::label(hardware.video)},
        {i18n("Sound card"), Hardware::label(hardware.sound)},
        {i18n("Floppy drives"), QString::number(hardware.floppies)},
    });
    return Exit::Success;
}

int runOsDetect(const Parsed &parsed)
{
    const QString path = parsed.positional.at(0);
    if (!QFileInfo(path).isFile()) {
        return reportError(Error{ErrorCode::NotFound, i18n("The ISO file %1 cannot be read.", path), {}});
    }
    const std::optional<OsEntry> os = OsList::detect(path);
    if (!os) {
        return reportError(Error{ErrorCode::NotFound, i18n("The operating system on %1 was not recognised.", path), {}});
    }
    if (parsed.json()) {
        printJson(osToJson(*os));
    } else {
        out() << os->id << u"  "_s << os->name << u"\n"_s;
        out().flush();
    }
    return Exit::Success;
}

int runOsEditions(const Parsed &parsed)
{
    const Result<QList<WindowsEdition>> editions = WindowsMedia::readIso(parsed.positional.at(0));
    if (!editions) {
        return reportError(editions.error());
    }
    if (parsed.json()) {
        QJsonArray array;
        for (const WindowsEdition &edition : *editions) {
            array.append(QJsonObject{{u"name"_s, edition.name},
                                     {u"displayName"_s, edition.displayName},
                                     {u"build"_s, edition.build},
                                     {u"language"_s, edition.language},
                                     {u"server"_s, edition.isServer},
                                     {u"unattended"_s, edition.isSupported()}});
        }
        printJson(QJsonObject{{u"editions"_s, array}});
        return Exit::Success;
    }
    QList<QStringList> rows{{i18n("EDITION"), i18n("DESCRIPTION"), i18n("BUILD"), i18n("LANGUAGE"), i18n("UNATTENDED")}};
    for (const WindowsEdition &edition : *editions) {
        rows.append({edition.name, edition.displayName, QString::number(edition.build), edition.language, edition.isSupported() ? i18n("yes") : i18n("no")});
    }
    printTable(rows);
    return Exit::Success;
}

} // namespace

QList<CommandSpec> miscCommands()
{
    return {
        CommandSpec{{u"os"_s, u"list"_s},
                    u"[<text>]"_s,
                    0,
                    1,
                    i18n("List the known operating systems, or those that contain a text."),
                    {jsonOption()},
                    runOsList},
        CommandSpec{{u"os"_s, u"show"_s},
                    u"<id>"_s,
                    1,
                    1,
                    i18n("Show the hardware that is proposed for an operating system."),
                    {OptionSpec{u"drivers"_s, {}, i18n("With a CD with virtio drivers in the second CD drive.")}, jsonOption()},
                    runOsShow},
        CommandSpec{{u"os"_s, u"detect"_s}, u"<iso>"_s, 1, 1, i18n("Tell which operating system an ISO file installs."), {jsonOption()}, runOsDetect},
        CommandSpec{{u"os"_s, u"editions"_s},
                    u"<iso>"_s,
                    1,
                    1,
                    i18n("List the editions of Microsoft Windows in an ISO file, and which of them can be installed unattended."),
                    {jsonOption()},
                    runOsEditions},
        CommandSpec{{u"doctor"_s},
                    {},
                    0,
                    0,
                    i18n("Check that this computer has everything needed, and say how to fix what is missing."),
                    {jsonOption()},
                    runDoctor},
        CommandSpec{{u"version"_s}, {}, 0, 0, i18n("Show the versions of the tool, the configuration format and QEMU."), {jsonOption()}, runVersion},
        CommandSpec{{u"internal"_s, u"unit-stop"_s}, u"<uuid>"_s, 1, 1, {}, {}, runUnitStop, true},
        CommandSpec{{u"internal"_s, u"unit-cleanup"_s}, u"<uuid>"_s, 1, 1, {}, {}, runUnitCleanup, true},
        CommandSpec{{u"sleep-pause"_s},
                    u"[on|off]"_s,
                    0,
                    1,
                    i18n("Show or set whether virtual machines are paused while this computer sleeps."),
                    {},
                    runSleepPause},
        CommandSpec{{u"internal"_s, u"krunner"_s}, {}, 0, 0, {}, {}, runKRunner, true},
        CommandSpec{{u"internal"_s, u"snapshots-due"_s}, {}, 0, 0, {}, {}, runSnapshotsDue, true},
        CommandSpec{{u"internal"_s, u"sleep-watch"_s}, {}, 0, 0, {}, {}, runSleepWatch, true},
        CommandSpec{{u"internal"_s, u"usb-watch"_s}, u"<uuid>"_s, 1, 1, {}, {}, runUsbWatch, true},
        CommandSpec{{u"internal"_s, u"capture"_s}, u"<uuid> <nic>"_s, 2, 2, {}, {}, runCapture, true},
        CommandSpec{{u"internal"_s, u"capture-end"_s}, u"<uuid> <nic>"_s, 2, 2, {}, {}, runCaptureEnd, true},
        CommandSpec{{u"internal"_s, u"man"_s}, {}, 0, 0, {}, {}, runMan, true},
    };
}

} // namespace PlasmaVm::Cli
