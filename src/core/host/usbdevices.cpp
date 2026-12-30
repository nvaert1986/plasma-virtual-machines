// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "host/usbdevices.h"

#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <libudev.h>
#include <linux/usbdevice_fs.h>
#include <memory>
#include <sys/ioctl.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace PlasmaVm::UsbDevices
{

namespace
{

/// Lower case hexadecimal digits of a fixed length, as the kernel writes them.
QString hexadecimal(const QString &file, int digits)
{
    const QString text = HostUse::readLine(file);
    const bool valid = text.size() == digits && std::ranges::all_of(text, [](QChar c) {
                           return (c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'f');
                       });
    return valid ? text : QString();
}

/// Names from the list of the distribution, for a device that does not say its own.
QString fromDatabase(const QString &vendorId, const QString &productId, const char *key)
{
    const std::unique_ptr<udev, decltype(&udev_unref)> context(udev_new(), udev_unref);
    if (!context) {
        return {};
    }
    const std::unique_ptr<udev_hwdb, decltype(&udev_hwdb_unref)> database(udev_hwdb_new(context.get()), udev_hwdb_unref);
    if (!database) {
        return {};
    }
    const QByteArray alias = u"usb:v%1p%2"_s.arg(vendorId.toUpper(), productId.toUpper()).toLatin1();
    udev_list_entry *entries = udev_hwdb_get_properties_list_entry(database.get(), alias.constData(), 0);
    udev_list_entry *entry = udev_list_entry_get_by_name(entries, key);
    return entry == nullptr ? QString() : QString::fromUtf8(udev_list_entry_get_value(entry));
}

QList<Role> rolesOf(const QDir &folder)
{
    QList<Role> roles;
    const auto add = [&roles](Role role) {
        if (!roles.contains(role)) {
            roles.append(role);
        }
    };
    const QStringList interfaces = folder.entryList({folder.dirName() + u":*"_s}, QDir::Dirs, QDir::Name);
    for (const QString &name : interfaces) {
        const QDir interface(folder.filePath(name));
        const QString kind = hexadecimal(interface.filePath(u"bInterfaceClass"_s), 2) + hexadecimal(interface.filePath(u"bInterfaceSubClass"_s), 2)
            + hexadecimal(interface.filePath(u"bInterfaceProtocol"_s), 2);
        if (kind == u"030101"_s) {
            add(Role::Keyboard);
        } else if (kind == u"030102"_s) {
            add(Role::Mouse);
        } else if (kind == u"e00101"_s) {
            add(Role::Bluetooth);
        } else if (interface.exists(u"net"_s)) {
            // Many network cards have a class of their own maker.
            add(Role::Network);
        }
    }
    return roles;
}

} // namespace

QList<Device> read(const HostUse::Source &source)
{
    QList<Device> devices;
    const QDir folder(QDir(source.root).filePath(u"sys/bus/usb/devices"_s));
    const QString base = QFileInfo(source.root).canonicalFilePath();
    const QStringList names = folder.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &name : names) {
        // The others are the interfaces of a device and the controllers.
        if (!isUsbPort(name)) {
            continue;
        }
        const QDir place(folder.filePath(name));
        Device device;
        device.port = name;
        device.vendorId = hexadecimal(place.filePath(u"idVendor"_s), 4);
        device.productId = hexadecimal(place.filePath(u"idProduct"_s), 4);
        device.bus = HostUse::readLine(place.filePath(u"busnum"_s)).toInt();
        device.address = HostUse::readLine(place.filePath(u"devnum"_s)).toInt();
        const bool possible = device.bus >= 1 && device.bus <= 999 && device.address >= 1 && device.address <= 127;
        if (!possible || device.vendorId.isEmpty() || device.productId.isEmpty() || hexadecimal(place.filePath(u"bDeviceClass"_s), 2) == u"09"_s) {
            continue;
        }
        device.maker = HostUse::readLine(place.filePath(u"manufacturer"_s)).left(120);
        device.product = HostUse::readLine(place.filePath(u"product"_s)).left(120);
        device.serial = HostUse::readLine(place.filePath(u"serial"_s)).left(120);
        device.speed = static_cast<int>(HostUse::readLine(place.filePath(u"speed"_s)).toDouble());
        device.roles = rolesOf(place);
        device.path = QFileInfo(place.path()).canonicalFilePath();
        if (base != u"/"_s && device.path.startsWith(base)) {
            device.path = device.path.sliced(base.size());
        }
        device.node = QDir(source.root).filePath(u"dev/bus/usb/%1/%2"_s.arg(device.bus, 3, 10, QChar(u'0')).arg(device.address, 3, 10, QChar(u'0')));
        if (device.maker.isEmpty()) {
            device.maker = fromDatabase(device.vendorId, device.productId, "ID_VENDOR_FROM_DATABASE");
        }
        if (device.product.isEmpty()) {
            device.product = fromDatabase(device.vendorId, device.productId, "ID_MODEL_FROM_DATABASE");
        }
        devices.append(device);
    }
    return devices;
}

QString title(const Device &device)
{
    QString name = device.product;
    if (!device.maker.isEmpty() && !name.startsWith(device.maker, Qt::CaseInsensitive)) {
        name = name.isEmpty() ? device.maker : i18nc("maker and product of a USB device", "%1 %2", device.maker, name);
    }
    return name.isEmpty() ? i18n("USB device %1:%2", device.vendorId, device.productId) : name;
}

QString title(const UsbDeviceConfig &device)
{
    if (device.match == UsbMatch::Port) {
        return i18n("whatever is in USB port %1", device.port);
    }
    return device.name.isEmpty() ? i18n("USB device %1:%2", device.vendorId, device.productId) : device.name;
}

bool matches(const UsbDeviceConfig &wanted, const Device &device)
{
    if (wanted.match == UsbMatch::Port) {
        return wanted.port == device.port;
    }
    return wanted.vendorId == device.vendorId && wanted.productId == device.productId && (wanted.serial.isEmpty() || wanted.serial == device.serial);
}

Result<Device> find(const QList<Device> &devices, const QString &text)
{
    QList<Device> found;
    for (const Device &device : devices) {
        if (text == device.port || text.toLower() == device.vendorId + u':' + device.productId) {
            found.append(device);
        }
    }
    if (found.isEmpty()) {
        return fail(ErrorCode::NotFound, i18n("This computer has no USB device \"%1\". See: plasma-vm usb list", text));
    }
    if (found.size() > 1) {
        QStringList ports;
        for (const Device &device : std::as_const(found)) {
            ports.append(device.port);
        }
        return fail(ErrorCode::Usage, i18n("There are several USB devices \"%1\". Name the port of one of them: %2", text, ports.join(u", "_s)));
    }
    return found.constFirst();
}

UsbDeviceConfig choice(const Device &device, UsbMatch match)
{
    UsbDeviceConfig wanted;
    wanted.match = match;
    wanted.name = title(device);
    if (match == UsbMatch::Port) {
        wanted.port = device.port;
        wanted.name.clear();
    } else {
        wanted.vendorId = device.vendorId;
        wanted.productId = device.productId;
        wanted.serial = device.serial;
    }
    return wanted;
}

QString inUse(const Device &device, const HostUse::State &state)
{
    QStringList uses;
    const QStringList disks = HostUse::disksBelow(state, device.path);
    for (const QString &disk : disks) {
        uses += HostUse::usesOf(state, disk);
    }
    if (uses.isEmpty()) {
        return {};
    }
    return i18n("This computer uses %1: %2. Unmount or release it first.", title(device), uses.join(u", "_s));
}

QString consequence(const Device &device)
{
    QStringList texts;
    for (const Role role : device.roles) {
        switch (role) {
        case Role::Keyboard:
            texts.append(i18n("This is a keyboard. This computer does not get its keys as long as the virtual machine has it."));
            break;
        case Role::Mouse:
            texts.append(i18n("This is a mouse. The pointer of this computer does not follow it as long as the virtual machine has it."));
            break;
        case Role::Network:
            texts.append(i18n("This is a network card. This computer loses the connections over it as long as the virtual machine has it."));
            break;
        case Role::Bluetooth:
            texts.append(
                i18n("This is a Bluetooth adapter. This computer loses everything that is connected over Bluetooth as long as the virtual machine has it."));
            break;
        }
    }
    return texts.join(u' ');
}

QList<int> interfacesOfPrograms(const Device &device, const HostUse::Source &source)
{
    // The driver that the kernel names for an interface that a program has.
    constexpr auto OfPrograms = "usbfs"_L1;
    QList<int> interfaces;
    const QDir folder(source.root + device.path);
    const QStringList names = folder.entryList({device.port + u":*"_s}, QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &name : names) {
        const QString place = folder.filePath(name);
        const QString number = hexadecimal(place + u"/bInterfaceNumber"_s, 2);
        const QString driver = QFileInfo(QFile::symLinkTarget(place + u"/driver"_s)).fileName();
        if (!number.isEmpty() && (driver.isEmpty() || driver == OfPrograms)) {
            interfaces.append(number.toInt(nullptr, 16));
        }
    }
    return interfaces;
}

Result<int> openForGuest(const Device &device, const HostUse::Source &source)
{
    const int file = ::open(QFile::encodeName(device.node).constData(), O_RDWR | O_CLOEXEC);
    if (file < 0) {
        return fail(ErrorCode::Io, i18n("Cannot open %1 (%2): %3", title(device), device.node, QString::fromLocal8Bit(std::strerror(errno))));
    }
    const QList<int> interfaces = interfacesOfPrograms(device, source);
    for (const int interface : interfaces) {
        usbdevfs_disconnect_claim claim{};
        claim.interface = static_cast<unsigned int>(interface);
        // Without success nothing is lost: QEMU then tries it in its own way.
        (void)::ioctl(file, USBDEVFS_DISCONNECT_CLAIM, &claim);
    }
    return file;
}

QString rightsProblem(const Device &device)
{
    if (::access(QFile::encodeName(device.node).constData(), R_OK | W_OK) == 0) {
        return {};
    }
    return i18n("You have no rights on %1 (%2). A udev rule for %3:%4 with TAG+=\"uaccess\", or membership of the group that owns the file, gives them.",
                title(device),
                device.node,
                device.vendorId,
                device.productId);
}

QString speedProblem(const Device &device, UsbController controller)
{
    if (controller == UsbController::Ehci && device.speed < 480) {
        return i18n("The USB 2 controller of the virtual machine takes no slow devices such as keyboards and mice. Choose USB 3 or USB 1 in its settings.");
    }
    if (controller == UsbController::Uhci && device.speed > 12) {
        return i18n(
            "The USB 1 controller of the virtual machine is too slow for this device. Choose USB 2 or USB 3 in its settings, when its system knows that.");
    }
    return {};
}

} // namespace PlasmaVm::UsbDevices
