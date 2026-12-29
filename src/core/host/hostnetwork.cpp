// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "host/hostnetwork.h"

#include "util/fileio.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <sys/stat.h>
#include <sys/xattr.h>
#include <unistd.h>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm::HostNetwork
{

namespace
{

const QString NetworkClass = u"/sys/class/net/"_s;
const QString BridgeRules = u"/etc/qemu/bridge.conf"_s;

QStringList interfaces()
{
    return QDir(NetworkClass).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
}

qint64 numberIn(const QString &path)
{
    const Result<QByteArray> text = readFileLimited(path, 64);
    bool ok = false;
    const qint64 number = text ? text->trimmed().toLongLong(&ok) : -1;
    return ok ? number : -1;
}

/// The files in a folder of device links, with their full path.
QStringList devicesIn(const QString &folder)
{
    QStringList paths;
    const QStringList names = QDir(folder).entryList(QDir::System | QDir::Files, QDir::Name);
    for (const QString &name : names) {
        paths.append(folder + u'/' + name);
    }
    return paths;
}

} // namespace

QStringList bridges()
{
    QStringList names = interfaces();
    names.removeIf([](const QString &name) {
        return !isBridge(name);
    });
    return names;
}

QStringList tapInterfaces()
{
    QStringList names = interfaces();
    names.removeIf([](const QString &name) {
        return !isOwnTap(name);
    });
    return names;
}

bool exists(const QString &name)
{
    return !name.isEmpty() && !name.contains(u'/') && QFileInfo::exists(NetworkClass + name);
}

bool isBridge(const QString &name)
{
    return exists(name) && QFileInfo(NetworkClass + name + u"/bridge"_s).isDir();
}

bool isOwnTap(const QString &name)
{
    const QString folder = NetworkClass + name;
    if (!exists(name) || !QFileInfo::exists(folder + u"/tun_flags"_s)) {
        return false;
    }
    // The rule of the kernel: no owner and no group means that everybody may use it. The flag
    // for TAP is 2; that for TUN, which has no Ethernet frames, is 1.
    const Result<QByteArray> flags = readFileLimited(folder + u"/tun_flags"_s, 64);
    bool ok = false;
    const uint value = flags ? flags->trimmed().toUInt(&ok, 0) : 0;
    const qint64 owner = numberIn(folder + u"/owner"_s);
    const qint64 group = numberIn(folder + u"/group"_s);
    std::array<gid_t, 256> groups{};
    const int count = ::getgroups(static_cast<int>(groups.size()), groups.data());
    const bool inGroup = group < 0 || std::cmp_equal(group, ::getegid()) || std::any_of(groups.begin(), groups.begin() + std::max(count, 0), [group](gid_t id) {
        return std::cmp_equal(group, id);
    });
    return ok && value % 4 == 2 && (owner < 0 || std::cmp_equal(owner, ::geteuid())) && inGroup;
}

std::optional<bool> isAllowed(const QString &text, const QString &bridge)
{
    bool allowed = false;
    bool denied = false;
    bool unknown = false;
    const QStringList lines = text.split(u'\n');
    for (const QString &line : lines) {
        // As the helper reads it: a comment starts anywhere, and words are divided by space.
        const QStringList words = line.section(u'#', 0, 0).simplified().split(u' ', Qt::SkipEmptyParts);
        if (words.size() != 2) {
            continue;
        }
        const bool matches = words.at(1) == bridge || words.at(1) == u"all"_s;
        allowed = allowed || (words.at(0) == u"allow"_s && matches);
        denied = denied || (words.at(0) == u"deny"_s && matches);
        unknown = unknown || words.at(0) == u"include"_s;
    }
    if (denied) {
        return false;
    }
    if (unknown) {
        return std::nullopt;
    }
    return allowed;
}

std::optional<bool> isAllowed(const QString &bridge)
{
    if (!QFileInfo::exists(BridgeRules)) {
        return false;
    }
    const Result<QByteArray> text = readFileLimited(BridgeRules, 64LL * 1024);
    return text ? isAllowed(QString::fromLocal8Bit(*text), bridge) : std::nullopt;
}

QString allowCommand(const QString &bridge)
{
    return u"echo \"allow %1\" >> %2"_s.arg(bridge, BridgeRules);
}

bool hasRights(const QString &helper)
{
    const QFileInfo info(helper);
    if (!info.isExecutable()) {
        return false;
    }
    // Either it runs as root, or the file has capabilities of its own.
    const bool asRoot = info.ownerId() == 0 && (info.permissions() & QFile::ExeUser) && [&helper] {
        struct stat data{};
        return ::stat(QFile::encodeName(helper).constData(), &data) == 0 && (data.st_mode & S_ISUID) != 0;
    }();
    return asRoot || ::getxattr(QFile::encodeName(helper).constData(), "security.capability", nullptr, 0) > 0;
}

QString freeAddress()
{
    const QList<QHostAddress> addresses = QNetworkInterface::allAddresses();
    for (int third = 56; third < 256; ++third) {
        const QHostAddress network(u"192.168.%1.0"_s.arg(third));
        const bool taken = std::ranges::any_of(addresses, [&network](const QHostAddress &used) {
            return used.isInSubnet(network, 24);
        });
        if (!taken) {
            return u"192.168.%1.1/24"_s.arg(third);
        }
    }
    return u"10.56.0.1/24"_s;
}

QStringList tapArguments(const QString &name, const QString &address)
{
    // IPv6 is off, because nothing would hand out a prefix. The interface never is the way out.
    return {u"connection"_s,    u"add"_s,          u"type"_s,   u"tun"_s,         u"mode"_s, u"tap"_s, u"owner"_s, QString::number(::geteuid()), u"ifname"_s, name, u"con-name"_s, name,
            u"ipv4.method"_s,   u"manual"_s,       u"ipv4.addresses"_s, address, u"ipv4.never-default"_s, u"yes"_s, u"ipv6.method"_s, u"disabled"_s};
}

QStringList serialPorts()
{
    QStringList ports = devicesIn(u"/dev/serial/by-id"_s);
    // Built-in ports have no such name. The kernel lists many that do not exist; those have no type.
    static const QRegularExpression builtIn(u"^ttyS[0-9]+\\z"_s);
    const QStringList names = QDir(u"/sys/class/tty"_s).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &name : names) {
        if (builtIn.match(name).hasMatch() && numberIn(u"/sys/class/tty/%1/type"_s.arg(name)) > 0) {
            ports.append(u"/dev/"_s + name);
        }
    }
    return ports;
}

} // namespace PlasmaVm::HostNetwork
