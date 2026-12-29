// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Commands for things of this computer that a VM can have: folders and USB devices (CFG-37).

#include "common.h"

#include "config/allocator.h"
#include "host/usbdevices.h"
#include "lifecycle/usbcontrol.h"
#include "manage/sharedfolders.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Cli
{

namespace
{

// ---------------------------------------------------------------------------------------
// Shared folders
// ---------------------------------------------------------------------------------------

int runShareList(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    QJsonArray array;
    QList<QStringList> rows{{i18nc("column", "NAME"), i18nc("column", "WAY"), i18nc("column", "ACCESS"), i18nc("column", "FOLDER")}};
    for (const SharedFolderConfig &folder : target->config.sharedFolders) {
        array.append(QJsonObject{{u"id"_s, folder.id}, {u"name"_s, folder.name}, {u"path"_s, folder.path}, {u"readOnly"_s, folder.readOnly}, {u"way"_s, toString(folder.way)}});
        rows.append({folder.name, toString(folder.way), folder.readOnly ? i18n("read-only") : i18n("read-write"), folder.path});
    }
    if (parsed.json()) {
        printJson(QJsonObject{{u"sharedFolders"_s, array}});
    } else {
        printTable(rows);
    }
    return Exit::Success;
}

void printShareUse(const SharedFolderConfig &folder)
{
    out() << i18n("In a Linux guest, for now: %1", SharedFolders::mountCommand(folder)) << u"\n"_s;
    out() << i18n("In a Linux guest, at every start, in /etc/fstab: %1", SharedFolders::fstabLine(folder)) << u"\n"_s;
    out() << SharedFolders::windowsText(folder) << u"\n"_s;
    out().flush();
}

int runShareAdd(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    SharedFolderConfig folder;
    folder.path = QDir::cleanPath(QFileInfo(parsed.positional.at(1)).absoluteFilePath());
    if (!QFileInfo(folder.path).isDir()) {
        return reportError(Error{ErrorCode::NotFound, i18n("There is no folder %1.", folder.path), {}});
    }
    folder.name = parsed.isSet(u"name"_s) ? parsed.value(u"name"_s) : SharedFolders::suggestedName(folder.path, target->config.sharedFolders);
    folder.readOnly = parsed.isSet(u"read-only"_s);
    if (parsed.isSet(u"way"_s)) {
        const Result<ShareWay> way = parseChoice(parsed.value(u"way"_s), QList{ShareWay::Virtiofs, ShareWay::NineP});
        if (!way) {
            return reportError(way.error());
        }
        folder.way = *way;
    }
    if (const QString question = SharedFolders::question(folder.path, target->world); !question.isEmpty()) {
        if (const int code = confirm(parsed, question); code != Exit::Success) {
            return code;
        }
    }
    if (const Status added = Allocator::addSharedFolder(target->config, folder); !added) {
        return reportError(added.error());
    }
    const int code = saveAndReport(*target, target->config, i18n("Shared %1 as \"%2\".", folder.path, folder.name));
    if (code == Exit::Success) {
        printShareUse(folder);
    }
    return code;
}

/// The position of a folder, by the name for the guest or by its identifier.
Result<qsizetype> findShare(const VmConfig &config, const QString &name)
{
    for (qsizetype i = 0; i < config.sharedFolders.size(); ++i) {
        if (config.sharedFolders.at(i).name == name || config.sharedFolders.at(i).id == name) {
            return i;
        }
    }
    return fail(ErrorCode::NotFound, i18n("%1 has no shared folder \"%2\". See: plasma-vm share list %1", config.name, name));
}

int runShareRemove(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const Result<qsizetype> index = findShare(target->config, parsed.positional.at(1));
    if (!index) {
        return reportError(index.error());
    }
    const SharedFolderConfig folder = target->config.sharedFolders.takeAt(*index);
    return saveAndReport(*target, target->config, i18n("%1 is no longer shared. The folder itself stays as it is.", folder.path));
}

int runShareHelp(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const Result<qsizetype> index = findShare(target->config, parsed.positional.at(1));
    if (!index) {
        return reportError(index.error());
    }
    printShareUse(target->config.sharedFolders.at(*index));
    return Exit::Success;
}

// ---------------------------------------------------------------------------------------
// USB devices
// ---------------------------------------------------------------------------------------

/// What this computer or a VM does with a device at this moment.
QString usbUse(const UsbDevices::Device &device, const HostUse::State &state)
{
    if (const QString vm = UsbControl::holder(device); !vm.isEmpty()) {
        return i18n("with %1", vm);
    }
    return UsbDevices::inUse(device, state).isEmpty() ? i18nc("a USB device that a VM can have", "free") : i18nc("a USB device with a mounted disk", "in use here");
}

int runUsbList(const Parsed &parsed)
{
    const HostUse::Source source = HostUse::thisComputer();
    const HostUse::State state = HostUse::read(source);
    const QList<UsbDevices::Device> devices = UsbDevices::read(source);
    QJsonArray array;
    QList<QStringList> rows{{i18nc("column", "PORT"), i18nc("column", "DEVICE"), i18nc("column", "USE"), i18nc("column", "NAME")}};
    for (const UsbDevices::Device &device : devices) {
        const QString numbers = device.vendorId + u':' + device.productId;
        array.append(QJsonObject{
            {u"port"_s, device.port},
            {u"vendor"_s, device.vendorId},
            {u"product"_s, device.productId},
            {u"serial"_s, device.serial},
            {u"name"_s, UsbDevices::title(device)},
            {u"vm"_s, UsbControl::holder(device)},
            {u"inUse"_s, UsbDevices::inUse(device, state)},
        });
        rows.append({device.port, numbers, usbUse(device, state), UsbDevices::title(device)});
    }
    if (parsed.json()) {
        printJson(QJsonObject{{u"usbDevices"_s, array}});
    } else {
        printTable(rows);
    }
    return Exit::Success;
}

int runUsbShow(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const Result<QString> runtimeDir = Paths::runtimeDir(target->config.uuid);
    const UsbControl::State state = runtimeDir ? UsbControl::State::load(*runtimeDir).value_or(UsbControl::State{}) : UsbControl::State{};
    QJsonArray array;
    QList<QStringList> rows{{i18nc("column", "ID"), i18nc("column", "PORT"), i18nc("column", "WHEN"), i18nc("column", "STATE"), i18nc("column", "NAME")}};
    const auto add = [&](const QString &id, const QString &port, bool always, bool connected, const QString &name) {
        const QString problem = state.problems.value(id);
        array.append(QJsonObject{{u"id"_s, id}, {u"port"_s, port}, {u"always"_s, always}, {u"connected"_s, connected}, {u"name"_s, name}, {u"problem"_s, problem}});
        const QString text = connected ? i18n("connected") : problem.isEmpty() ? i18n("not connected") : i18nc("a USB device that a VM cannot get now", "refused");
        rows.append({id.isEmpty() ? u"-"_s : id, port.isEmpty() ? u"-"_s : port, always ? i18nc("a USB device for every start", "always") : i18nc("a USB device for the present run", "for now"), text, name});
    };
    for (const UsbDeviceConfig &device : target->config.usbDevices) {
        const auto attached = std::ranges::find(state.devices, device.id, &UsbControl::Attached::choice);
        const bool connected = attached != state.devices.end();
        add(device.id, connected ? attached->port : device.port, true, connected, UsbDevices::title(device));
    }
    for (const UsbControl::Attached &attached : state.devices) {
        if (!std::ranges::contains(target->config.usbDevices, attached.choice, &UsbDeviceConfig::id)) {
            add({}, attached.port, false, true, attached.title);
        }
    }
    if (parsed.json()) {
        printJson(QJsonObject{{u"usbDevices"_s, array}});
    } else {
        printTable(rows);
    }
    return Exit::Success;
}

/// Finds a device and asks the question for what this computer would miss (USB-6).
Result<UsbDevices::Device> chooseDevice(const Parsed &parsed, int *code)
{
    const Result<UsbDevices::Device> device = UsbDevices::find(UsbDevices::read(HostUse::thisComputer()), parsed.positional.at(1));
    if (device) {
        if (const QString consequence = UsbDevices::consequence(*device); !consequence.isEmpty()) {
            *code = confirm(parsed, i18n("%1 Do you want that?", consequence));
        }
    }
    return device;
}

int runUsbAdd(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    int code = Exit::Success;
    const QString text = parsed.positional.at(1);
    UsbDeviceConfig wanted;
    if (parsed.isSet(u"port"_s) && isUsbPort(text)) {
        // Nothing has to be in the port now.
        wanted.match = UsbMatch::Port;
        wanted.port = text;
        const QList<UsbDevices::Device> devices = UsbDevices::read(HostUse::thisComputer());
        const auto there = std::ranges::find(devices, text, &UsbDevices::Device::port);
        const QString consequence = there == devices.end() ? QString() : UsbDevices::consequence(*there);
        if (!consequence.isEmpty()) {
            code = confirm(parsed, i18n("%1 Do you want that?", consequence));
        }
        if (code != Exit::Success) {
            return code;
        }
    } else {
        const Result<UsbDevices::Device> device = chooseDevice(parsed, &code);
        if (!device) {
            return reportError(device.error());
        }
        if (code != Exit::Success) {
            return code;
        }
        wanted = UsbDevices::choice(*device, parsed.isSet(u"port"_s) ? UsbMatch::Port : UsbMatch::Device);
    }
    if (const Status added = Allocator::addUsbDevice(target->config, wanted); !added) {
        return reportError(added.error());
    }
    return saveAndReport(*target, target->config, i18n("The virtual machine gets %1 at every start, as %2.", UsbDevices::title(wanted), target->config.usbDevices.constLast().id));
}

int runUsbRemove(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QString id = parsed.positional.at(1);
    const auto found = std::ranges::find(target->config.usbDevices, id, &UsbDeviceConfig::id);
    if (found == target->config.usbDevices.end()) {
        return reportError(Error{ErrorCode::NotFound, i18n("%1 has no USB device \"%2\" in its settings. See: plasma-vm usb show %1", target->config.name, id), {}});
    }
    target->config.usbDevices.erase(found);
    return saveAndReport(*target, target->config, i18n("Removed %1.", id));
}

int runUsbConnect(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    int code = Exit::Success;
    const Result<UsbDevices::Device> device = chooseDevice(parsed, &code);
    if (!device) {
        return reportError(device.error());
    }
    if (code != Exit::Success) {
        return code;
    }
    if (const Status attached = UsbControl::attach(target->config, *device); !attached) {
        return reportError(attached.error());
    }
    out() << i18n("%1 has %2 until it is given back or the virtual machine stops.", target->config.name, UsbDevices::title(*device)) << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int runUsbDisconnect(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    // A device that is gone from this computer can still be named by its port.
    QString port = parsed.positional.at(1);
    if (!isUsbPort(port)) {
        const Result<UsbDevices::Device> device = UsbDevices::find(UsbDevices::read(HostUse::thisComputer()), port);
        if (!device) {
            return reportError(device.error());
        }
        port = device->port;
    }
    if (const Status released = UsbControl::release(target->config, port); !released) {
        return reportError(released.error());
    }
    out() << i18n("The USB device in port %1 is with this computer again.", port) << u"\n"_s;
    out().flush();
    return Exit::Success;
}

} // namespace

QList<CommandSpec> computerCommands()
{
    return {
        CommandSpec{{u"share"_s, u"list"_s}, u"<vm>"_s, 1, 1, i18n("List the folders of this computer that a virtual machine can use."), {jsonOption()}, runShareList},
        CommandSpec{{u"share"_s, u"add"_s},
                    u"<vm> <folder>"_s,
                    2,
                    2,
                    i18n("Share a folder of this computer with a virtual machine. What the guest writes in it belongs to you."),
                    {OptionSpec{u"name"_s, u"name"_s, i18n("What the guest calls it. Without this option it is the name of the folder.")},
                     OptionSpec{u"read-only"_s, {}, i18n("The guest can only read.")},
                     OptionSpec{u"way"_s, u"way"_s, i18n("virtiofs (default), or 9p for Linux before 5.4.")},
                     yesOption()},
                    runShareAdd},
        CommandSpec{{u"share"_s, u"remove"_s}, u"<vm> <name>"_s, 2, 2, i18n("Stop sharing a folder. The folder itself stays as it is."), {}, runShareRemove},
        CommandSpec{{u"share"_s, u"help"_s}, u"<vm> <name>"_s, 2, 2, i18n("Show how to use a shared folder in the guest."), {}, runShareHelp},
        CommandSpec{{u"usb"_s, u"list"_s}, {}, 0, 0, i18n("List the USB devices of this computer."), {jsonOption()}, runUsbList},
        CommandSpec{{u"usb"_s, u"show"_s}, u"<vm>"_s, 1, 1, i18n("List the USB devices of this computer that a virtual machine has or should have."), {jsonOption()}, runUsbShow},
        CommandSpec{{u"usb"_s, u"add"_s},
                    u"<vm> <device>"_s,
                    2,
                    2,
                    i18n("Give a virtual machine a USB device at every start. The device is a port such as 1-4.2, or vendor:product such as 046d:c52b. When it is not there, the virtual machine gets it as soon as it is plugged in."),
                    {OptionSpec{u"port"_s, {}, i18n("Give it whatever is in that port, instead of this one device in any port.")}, yesOption()},
                    runUsbAdd},
        CommandSpec{{u"usb"_s, u"remove"_s}, u"<vm> <id>"_s, 2, 2, i18n("Take a USB device out of the settings of a virtual machine."), {}, runUsbRemove},
        CommandSpec{{u"usb"_s, u"connect"_s}, u"<vm> <device>"_s, 2, 2, i18n("Give a running virtual machine a USB device for now."), {yesOption()}, runUsbConnect},
        CommandSpec{{u"usb"_s, u"disconnect"_s}, u"<vm> <device>"_s, 2, 2, i18n("Take a USB device back from a running virtual machine."), {}, runUsbDisconnect},
    };
}

} // namespace PlasmaVm::Cli
