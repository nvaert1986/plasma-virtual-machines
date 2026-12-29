// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "storage/wallet.h"

#include "util/paths.h"

#include <KLocalizedString>

#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QVariantList>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Wallet
{

namespace
{

constexpr QLatin1StringView Service("org.kde.kwalletd6");
constexpr QLatin1StringView ObjectPath("/modules/kwalletd6");
constexpr QLatin1StringView Interface("org.kde.KWallet");
constexpr QLatin1StringView Application("plasma-virtual-machines");
constexpr QLatin1StringView Folder("plasma-virtual-machines");
constexpr int CallTimeoutMs = 10000;
/// The user may have to type the password of the wallet.
constexpr int OpenTimeoutMs = 5 * 60 * 1000;

/// The bus of the desktop, or that of a test (TST-40).
QDBusConnection bus()
{
    const QString address = qEnvironmentVariable("PLASMA_VM_WALLET_BUS");
    return address.isEmpty() ? QDBusConnection::sessionBus() : QDBusConnection::connectToBus(address, u"plasma-vm-wallet"_s);
}

std::optional<QVariant> call(const QString &method, const QVariantList &arguments = {}, int timeoutMs = CallTimeoutMs)
{
    QDBusMessage message = QDBusMessage::createMethodCall(QString(Service), QString(ObjectPath), QString(Interface), method);
    message.setArguments(arguments);
    const QDBusMessage reply = bus().call(message, QDBus::Block, timeoutMs);
    if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty()) {
        return std::nullopt;
    }
    return reply.arguments().constFirst();
}

QString keyOf(const QUuid &vm)
{
    return Paths::uuidText(vm);
}

QString walletName()
{
    return call(u"networkWallet"_s).value_or(QVariant()).toString();
}

std::optional<int> open()
{
    const QString name = walletName();
    if (name.isEmpty()) {
        return std::nullopt;
    }
    const std::optional<QVariant> handle = call(u"open"_s, {name, qlonglong{0}, QString(Application)}, OpenTimeoutMs);
    return handle && handle->toInt() >= 0 ? std::optional(handle->toInt()) : std::nullopt;
}

} // namespace

bool isAvailable()
{
    const QDBusConnection connection = bus();
    return connection.isConnected() && call(u"isEnabled"_s).value_or(QVariant(false)).toBool();
}

bool has(const QUuid &vm)
{
    // Both answer without opening the wallet, and say so when there is something.
    const QString name = isAvailable() ? walletName() : QString();
    if (name.isEmpty()) {
        return false;
    }
    const std::optional<QVariant> missing = call(u"keyDoesNotExist"_s, {name, QString(Folder), keyOf(vm)});
    return missing && !missing->toBool();
}

std::optional<QString> read(const QUuid &vm)
{
    if (!has(vm)) {
        return std::nullopt;
    }
    const std::optional<int> handle = open();
    if (!handle) {
        return std::nullopt;
    }
    const QString password = call(u"readPassword"_s, {*handle, QString(Folder), keyOf(vm), QString(Application)}).value_or(QVariant()).toString();
    return password.isEmpty() ? std::nullopt : std::optional(password);
}

Status write(const QUuid &vm, const QString &password)
{
    const Error refused{ErrorCode::Failure, i18n("KWallet did not remember the password of the encrypted disks."), {}};
    const std::optional<int> handle = isAvailable() ? open() : std::nullopt;
    if (!handle) {
        return fail(refused);
    }
    if (!call(u"hasFolder"_s, {*handle, QString(Folder), QString(Application)}).value_or(QVariant(false)).toBool()) {
        (void)call(u"createFolder"_s, {*handle, QString(Folder), QString(Application)});
    }
    const std::optional<QVariant> written = call(u"writePassword"_s, {*handle, QString(Folder), keyOf(vm), password, QString(Application)});
    return written && written->toInt() == 0 ? Status{} : Status(fail(refused));
}

void remove(const QUuid &vm)
{
    if (!has(vm)) {
        return;
    }
    if (const std::optional<int> handle = open()) {
        (void)call(u"removeEntry"_s, {*handle, QString(Folder), keyOf(vm), QString(Application)});
    }
}

} // namespace PlasmaVm::Wallet
