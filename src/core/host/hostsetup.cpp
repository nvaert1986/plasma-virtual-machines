// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "host/hostsetup.h"

#include "config/vmconfig.h"
#include "host/hostcards.h"
#include "host/hostnetwork.h"
#include "host/hostuse.h"
#include "util/fileio.h"
#include "util/paths.h"
#include "util/process.h"

#include <KLocalizedString>

#include <QDeadlineTimer>
#include <QDir>
#include <QHostAddress>
#include <QNetworkInterface>
#include <QRegularExpression>
#include <QThread>

#include <algorithm>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace PlasmaVm::HostSetup
{

namespace
{

/// Time to find and type a password.
constexpr int PasswordTimeoutMs = 300000;

/// What pkexec says when the user closes the question for the password, and when the password was
/// not right.
constexpr int Dismissed = 126;
constexpr int NotAuthorized = 127;

constexpr qint64 MaxRulesBytes = 64LL * 1024;

QStringList errorLines(const ProcessOutput &output)
{
    return QString::fromLocal8Bit(output.standardError).trimmed().split(u'\n', Qt::SkipEmptyParts);
}

/// Runs the part of the application that is root for a moment. @p command does the same by hand.
Status runSetup(const QStringList &arguments, const QString &refused, const QString &command, const QString &failed)
{
    const QString program = Paths::setupBinary();
    if (program.isEmpty()) {
        return fail(ErrorCode::NotFound, i18n("plasma-vm-setup, a part of this application, was not found."), {i18n("Install the application again.")});
    }
    const Result<ProcessOutput> done = runProcess(Paths::pkexecBinary(), QStringList{program} + arguments, PasswordTimeoutMs);
    if (!done) {
        return fail(done.error());
    }
    if (done->exitCode == Dismissed || done->exitCode == NotAuthorized) {
        return fail(ErrorCode::Failure, refused, {i18n("As root, this does the same: %1", command)});
    }
    if (done->exitCode != 0) {
        return fail(ErrorCode::Failure, failed, errorLines(*done));
    }
    return {};
}

} // namespace

Status allowBridge(const QString &bridge)
{
    if (!HostNetwork::isBridge(bridge)) {
        return fail(ErrorCode::NotFound, i18n("This computer has no bridge named %1.", bridge));
    }
    if (HostNetwork::isAllowed(bridge) == true) {
        return {};
    }
    return runSetup({u"allow-bridge"_s, bridge},
                    i18n("The bridge was not allowed, because no administrator agreed."),
                    HostNetwork::allowCommand(bridge),
                    i18n("The bridge %1 could not be allowed.", bridge));
}

bool isFuseShared()
{
    const Result<QByteArray> rules = readFileLimited(QDir(HostUse::thisComputer().root).filePath(u"etc/fuse.conf"_s), MaxRulesBytes);
    const QList<QByteArray> lines = rules ? rules->split('\n') : QList<QByteArray>();
    return std::ranges::any_of(lines, [](const QByteArray &line) {
        return line.trimmed() == "user_allow_other";
    });
}

QString shareFuseCommand()
{
    return u"echo user_allow_other >> /etc/fuse.conf"_s;
}

Status shareFuse()
{
    if (isFuseShared()) {
        return {};
    }
    return runSetup({u"share-fuse"_s},
                    i18n("Nothing was changed, because no administrator agreed."),
                    shareFuseCommand(),
                    i18n("The settings of FUSE could not be changed."));
}

Result<QStringList> takeCards(const QList<CardRequest> &cards, qint64 lockedMiB)
{
    const QString program = Paths::setupBinary();
    if (program.isEmpty()) {
        return fail(ErrorCode::NotFound, i18n("plasma-vm-setup, a part of this application, was not found."), {i18n("Install the application again.")});
    }
    QStringList arguments{program, u"take-cards"_s, QString::number(lockedMiB)};
    for (const CardRequest &card : cards) {
        arguments.append(card.request);
    }
    const Result<ProcessOutput> done = runProcess(Paths::pkexecBinary(), arguments, PasswordTimeoutMs);
    if (!done) {
        return fail(done.error());
    }
    QStringList lines = QString::fromLocal8Bit(done->standardOutput).split(u'\n', Qt::SkipEmptyParts);
    if (done->exitCode == Dismissed || done->exitCode == NotAuthorized) {
        return fail(ErrorCode::Failure, i18n("The virtual machine did not get its cards, because no administrator agreed."));
    }
    if (const QString first = lines.value(0); first.startsWith("problem "_L1)) {
        const QString address = first.section(u' ', 2, 2);
        const QList<HostCards::Card> present = HostCards::read(HostUse::thisComputer());
        const auto card = std::ranges::find(present, address, &HostCards::Card::address);
        return fail(ErrorCode::Preflight,
                    HostCards::problemText(first.section(u' ', 1, 1),
                                           card == present.end() ? HostCards::shortAddress(address) : HostCards::title(*card),
                                           first.section(u' ', 3).trimmed()));
    }
    if (done->exitCode != 0 || lines.size() != cards.size() || !std::ranges::all_of(lines, isCardAddress)) {
        return fail(ErrorCode::Failure, i18n("The cards could not be given to the virtual machine."), errorLines(*done));
    }
    return lines;
}

Status checkAddress(const QString &address)
{
    static const QRegularExpression pattern(u"^([0-9]{1,3}(?:\\.[0-9]{1,3}){3})/([0-9]{1,2})\\z"_s);
    const QRegularExpressionMatch match = pattern.match(address);
    const QHostAddress host(match.captured(1));
    const int length = match.captured(2).toInt();
    if (!match.hasMatch() || host.protocol() != QAbstractSocket::IPv4Protocol || length < 8 || length > 30) {
        return fail(ErrorCode::Usage, i18n("\"%1\" is not an address with the length of its network, such as 192.168.56.1/24.", address));
    }
    const quint32 value = host.toIPv4Address();
    const quint32 hostPart = value & (0xffffffffU >> static_cast<unsigned>(length));
    if (hostPart == 0 || hostPart == (0xffffffffU >> static_cast<unsigned>(length)) || host.isLoopback() || host.isMulticast() || (value >> 24U) == 0
        || (value >> 24U) >= 224) {
        return fail(ErrorCode::Usage, i18n("%1 cannot be the address of a computer.", match.captured(1)));
    }
    const QList<QNetworkInterface> interfaces = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface &interface : interfaces) {
        const QList<QNetworkAddressEntry> entries = interface.addressEntries();
        for (const QNetworkAddressEntry &entry : entries) {
            if (entry.ip().protocol() == QAbstractSocket::IPv4Protocol
                && (entry.ip().isInSubnet(host, length) || host.isInSubnet(entry.ip(), entry.prefixLength()))) {
                return fail(ErrorCode::Usage,
                            i18n("This network overlaps with that of %1 (%2). Choose another address.", interface.name(), entry.ip().toString()));
            }
        }
    }
    return {};
}

Status createHostInterface(const QString &name, const QString &address)
{
    // A dash in front would be an option to nmcli.
    if (!isInterfaceName(name) || name.startsWith(u'-')) {
        return fail(ErrorCode::Usage, i18n("\"%1\" cannot be the name of an interface.", name));
    }
    if (HostNetwork::isOwnTap(name)) {
        return {};
    }
    if (HostNetwork::exists(name)) {
        return fail(ErrorCode::WrongState, i18n("This computer already has another interface named %1. Choose another name.", name));
    }
    if (const Status valid = checkAddress(address); !valid) {
        return valid;
    }
    const QString program = Paths::networkManagerTool();
    if (program.isEmpty()) {
        return fail(ErrorCode::NotFound,
                    i18n("NetworkManager was not found, so the interface cannot be made here."),
                    {i18n("As root, until the computer restarts: %1",
                          u"ip tuntap add %1 mode tap user %2 && ip address add %3 dev %1 && ip link set %1 up"_s.arg(name).arg(::getuid()).arg(address))});
    }
    const Result<ProcessOutput> done = runProcess(program, HostNetwork::tapArguments(name, address), PasswordTimeoutMs);
    if (!done) {
        return fail(done.error());
    }
    if (done->exitCode != 0) {
        return fail(ErrorCode::Failure, i18n("NetworkManager did not make the interface %1.", name), errorLines(*done));
    }
    for (const QDeadlineTimer deadline(10000); !HostNetwork::isOwnTap(name); QThread::msleep(100)) {
        if (deadline.hasExpired()) {
            return fail(ErrorCode::Timeout,
                        i18n("NetworkManager stored the connection %1, but the interface did not appear.", name),
                        {i18n("To see why: nmcli connection up %1", name)});
        }
    }
    return {};
}

} // namespace PlasmaVm::HostSetup
