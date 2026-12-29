// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "host/hostuse.h"

#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>

#include <algorithm>
#include <libudev.h>
#include <memory>

using namespace Qt::StringLiterals;

namespace PlasmaVm::HostUse
{

namespace
{

constexpr qint64 MaxFileBytes = 4LL * 1024 * 1024;

QByteArray readAll(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.read(MaxFileBytes) : QByteArray();
}

/// The kernel writes white space and backslashes in names as octal numbers.
QString unescape(const QByteArray &text)
{
    QByteArray result;
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text.at(i) == '\\' && i + 3 < text.size()) {
            bool ok = false;
            const int code = text.mid(i + 1, 3).toInt(&ok, 8);
            if (ok && code > 0 && code < 256) {
                result += static_cast<char>(code);
                i += 3;
                continue;
            }
        }
        result += text.at(i);
    }
    return QString::fromUtf8(result);
}

QHash<QString, QString> udevProperties(const QString &name)
{
    QHash<QString, QString> properties;
    const std::unique_ptr<udev, decltype(&udev_unref)> context(udev_new(), udev_unref);
    if (!context) {
        return properties;
    }
    const std::unique_ptr<udev_device, decltype(&udev_device_unref)> device(
        udev_device_new_from_subsystem_sysname(context.get(), "block", name.toUtf8().constData()),
        udev_device_unref);
    if (!device) {
        return properties;
    }
    for (udev_list_entry *entry = udev_device_get_properties_list_entry(device.get()); entry != nullptr; entry = udev_list_entry_get_next(entry)) {
        properties.insert(QString::fromUtf8(udev_list_entry_get_name(entry)), QString::fromUtf8(udev_list_entry_get_value(entry)));
    }
    return properties;
}

/// The same from a file with KEY=VALUE in each line.
QHash<QString, QString> inventedProperties(const QString &file)
{
    QHash<QString, QString> properties;
    const QList<QByteArray> lines = readAll(file).split('\n');
    for (const QByteArray &line : lines) {
        if (const qsizetype equals = line.indexOf('='); equals > 0) {
            properties.insert(QString::fromUtf8(line.first(equals)), QString::fromUtf8(line.sliced(equals + 1)));
        }
    }
    return properties;
}

/// Whether @p file, as the mounts and the swap list write it, is this device.
bool isNamed(const BlockDevice &device, const QString &file)
{
    return file == u"/dev/"_s + device.name || (!device.mapperName.isEmpty() && file == u"/dev/mapper/"_s + device.mapperName);
}

void addUses(const State &state, const BlockDevice &device, QStringList &uses, QSet<QString> &seen)
{
    if (seen.contains(device.name)) {
        return;
    }
    seen.insert(device.name);
    const auto add = [&uses](const QString &text) {
        if (!uses.contains(text)) {
            uses.append(text);
        }
    };
    for (const Mount &mount : state.mounts) {
        if (mount.number == device.number || isNamed(device, mount.source)) {
            add(i18n("mounted at %1", mount.place));
        }
    }
    if (std::ranges::any_of(state.swaps, [&device](const QString &swap) {
            return isNamed(device, swap);
        })) {
        add(i18n("swap space of this computer"));
    }
    if (state.multiDevices.contains(device.name)) {
        add(i18n("part of a mounted file system over several disks"));
    }
    // These two do not tell which disks they have open, so every one of theirs counts.
    if (device.content == "bcachefs"_L1 && std::ranges::contains(state.mounts, u"bcachefs"_s, &Mount::type)) {
        add(i18n("part of a mounted file system over several disks"));
    }
    if (device.content == "zfs_member"_L1 && state.zfsPools) {
        add(i18n("part of a ZFS pool"));
    }
    if (std::ranges::any_of(state.looped, [&device](const QString &file) {
            return isNamed(device, file);
        })) {
        add(i18n("in use by a loop device"));
    }
    for (const QString &holder : device.holders) {
        const auto found = std::ranges::find(state.devices, holder, &BlockDevice::name);
        const bool known = found != state.devices.end();
        const qsizetype before = uses.size();
        if (known) {
            addUses(state, *found, uses, seen);
        }
        if (uses.size() == before) {
            // Nothing is mounted from it, but it is open.
            add(i18n("in use by %1 (encryption, LVM or RAID)", known && !found->mapperName.isEmpty() ? found->mapperName : holder));
        }
    }
    for (const BlockDevice &other : state.devices) {
        if (other.disk == device.name) {
            addUses(state, other, uses, seen);
        }
    }
}

} // namespace

Source thisComputer()
{
    const QString invented = qEnvironmentVariable("PLASMA_VM_HOST_ROOT");
    if (invented.isEmpty()) {
        return {u"/"_s, udevProperties};
    }
    return {invented, [invented](const QString &name) {
                return inventedProperties(QDir(invented).filePath(u"udev/"_s + name));
            }};
}

QStringList unitEnvironment()
{
    QStringList variables;
    for (const char *name : {"XDG_CONFIG_HOME",
                             "XDG_STATE_HOME",
                             "XDG_CACHE_HOME",
                             "PLASMA_VM_BROWSE_IDLE_SEC",
                             "PLASMA_VM_HOST_ROOT",
                             "PLASMA_VM_UDISKS_BUS",
                             "PLASMA_VM_LOGIND_BUS"}) {
        if (qEnvironmentVariableIsSet(name)) {
            variables.append(QString::fromLatin1(name) + u'=' + qEnvironmentVariable(name));
        }
    }
    return variables;
}

QString readLine(const QString &file)
{
    QString text = QString::fromUtf8(readAll(file).left(4096)).section(u'\n', 0, 0);
    std::ranges::replace_if(
        text,
        [](QChar c) {
            return !c.isPrint();
        },
        QChar(u' '));
    return text.simplified();
}

QList<Mount> parseMounts(const QByteArray &text)
{
    QList<Mount> mounts;
    const QList<QByteArray> lines = text.split('\n');
    for (const QByteArray &line : lines) {
        // 36 35 98:0 /root /place options [optional fields] - type source options
        const QList<QByteArray> fields = line.split(' ');
        const qsizetype separator = fields.indexOf("-", 6);
        if (separator < 0 || separator + 2 >= fields.size() || !fields.at(2).contains(':')) {
            continue;
        }
        mounts.append(
            Mount{QString::fromUtf8(fields.at(2)), unescape(fields.at(separator + 2)), unescape(fields.at(4)), QString::fromUtf8(fields.at(separator + 1))});
    }
    return mounts;
}

QStringList parseSwaps(const QByteArray &text)
{
    QStringList swaps;
    const QList<QByteArray> lines = text.split('\n');
    for (const QByteArray &line : lines) {
        // The first line holds the names of the columns.
        if (line.startsWith('/')) {
            swaps.append(unescape(line.first(std::min(line.size(), std::max<qsizetype>(line.indexOf(' '), 0)))));
        }
    }
    swaps.removeAll(QString());
    return swaps;
}

State read(const Source &source)
{
    State state;
    const QDir root(source.root);
    state.mounts = parseMounts(readAll(root.filePath(u"proc/self/mountinfo"_s)));
    state.swaps = parseSwaps(readAll(root.filePath(u"proc/swaps"_s)));

    const QDir blocks(root.filePath(u"sys/class/block"_s));
    const QString base = QFileInfo(source.root).canonicalFilePath();
    const QStringList names = blocks.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &name : names) {
        const QDir folder(blocks.filePath(name));
        BlockDevice device;
        device.name = name;
        device.number = readLine(folder.filePath(u"dev"_s));
        device.path = QFileInfo(folder.path()).canonicalFilePath();
        if (base != u"/"_s && device.path.startsWith(base)) {
            device.path = device.path.sliced(base.size());
        }
        if (QFileInfo::exists(folder.filePath(u"partition"_s))) {
            device.disk = QFileInfo(QFileInfo(device.path).path()).fileName();
        }
        device.holders = QDir(folder.filePath(u"holders"_s)).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        device.mapperName = readLine(folder.filePath(u"dm/name"_s));
        device.content = source.udev ? source.udev(name).value(u"ID_FS_TYPE"_s) : QString();
        if (const QString behind = readLine(folder.filePath(u"loop/backing_file"_s)); behind.startsWith("/dev/"_L1)) {
            state.looped.append(behind);
        }
        state.devices.append(device);
    }

    state.zfsPools = !QDir(root.filePath(u"proc/spl/kstat/zfs"_s)).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty();
    const QDir btrfs(root.filePath(u"sys/fs/btrfs"_s));
    const QStringList systems = btrfs.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &system : systems) {
        state.multiDevices += QDir(btrfs.filePath(system + u"/devices"_s)).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    }
    return state;
}

QStringList usesOf(const State &state, const QString &disk)
{
    QStringList uses;
    QSet<QString> seen;
    if (const auto found = std::ranges::find(state.devices, disk, &BlockDevice::name); found != state.devices.end()) {
        addUses(state, *found, uses, seen);
    }
    return uses;
}

QStringList disksBelow(const State &state, const QString &path)
{
    QStringList disks;
    for (const BlockDevice &device : state.devices) {
        if (device.disk.isEmpty() && !path.isEmpty() && device.path.startsWith(path + u'/')) {
            disks.append(device.name);
        }
    }
    return disks;
}

} // namespace PlasmaVm::HostUse
