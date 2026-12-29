// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "browse/udisks.h"

#include <KLocalizedString>

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusUnixFileDescriptor>
#include <QDeadlineTimer>
#include <QThread>
#include <QVariantMap>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Udisks
{

namespace
{

using Interfaces = QMap<QString, QVariantMap>;
using Objects = QMap<QDBusObjectPath, Interfaces>;

constexpr QLatin1StringView Service("org.freedesktop.UDisks2");
constexpr QLatin1StringView Block("org.freedesktop.UDisks2.Block");
constexpr QLatin1StringView Encrypted("org.freedesktop.UDisks2.Encrypted");
constexpr QLatin1StringView Filesystem("org.freedesktop.UDisks2.Filesystem");
constexpr QLatin1StringView Loop("org.freedesktop.UDisks2.Loop");
constexpr int CallTimeoutMs = 25000;
/// Somebody may have to type a password of this computer; and a key of LUKS takes seconds, by design.
constexpr int LongTimeoutMs = 180000;

QDBusConnection bus()
{
    const QString address = qEnvironmentVariable("PLASMA_VM_UDISKS_BUS");
    return address.isEmpty() ? QDBusConnection::systemBus() : QDBusConnection::connectToBus(address, u"plasma-vm-udisks"_s);
}

Error callError(const QDBusMessage &reply)
{
    const QString name = reply.errorName();
    const QStringList details{reply.errorMessage()};
    if (name.contains("NotAuthorized"_L1)) {
        return Error{ErrorCode::Failure, i18n("This computer does not let you open the partition."), details};
    }
    if (name == "org.freedesktop.DBus.Error.ServiceUnknown"_L1 || name == "org.freedesktop.DBus.Error.Disconnected"_L1) {
        return Error{ErrorCode::Preflight, i18n("UDisks is not installed or does not run. It is needed to look at the files of a disk."), details};
    }
    if (name == "org.freedesktop.DBus.Error.NoReply"_L1 || name == "org.freedesktop.DBus.Error.Timeout"_L1) {
        return Error{ErrorCode::Timeout, i18n("UDisks did not answer in time."), details};
    }
    return Error{ErrorCode::Failure, i18n("UDisks could not open the partition."), details};
}

/// The first value of the answer.
Result<QVariant> call(const QString &object, QLatin1StringView interface, const QString &method, const QVariantList &arguments, int timeoutMs = CallTimeoutMs)
{
    QDBusMessage message = QDBusMessage::createMethodCall(QString(Service), object, QString(interface), method);
    message.setArguments(arguments);
    message.setInteractiveAuthorizationAllowed(true);
    const QDBusMessage reply = bus().call(message, QDBus::Block, timeoutMs);
    if (reply.type() == QDBusMessage::ErrorMessage) {
        return fail(callError(reply));
    }
    return reply.arguments().value(0);
}

QVariant property(const QString &object, QLatin1StringView interface, const QString &name)
{
    const Result<QVariant> value = call(object, "org.freedesktop.DBus.Properties"_L1, u"Get"_s, {QString(interface), name});
    return value ? value->value<QDBusVariant>().variant() : QVariant();
}

Objects objects()
{
    static const bool isRegistered = [] {
        qDBusRegisterMetaType<Interfaces>();
        qDBusRegisterMetaType<Objects>();
        return true;
    }();
    Q_UNUSED(isRegistered)
    const Result<QVariant> all = call(u"/org/freedesktop/UDisks2"_s, "org.freedesktop.DBus.ObjectManager"_L1, u"GetManagedObjects"_s, {});
    return all ? qdbus_cast<Objects>(*all) : Objects();
}

bool isMounted(const QVariant &mountPoints)
{
    return !qdbus_cast<QByteArrayList>(mountPoints).isEmpty();
}

/// Things that are not there any more are what was wanted.
Status done(const Result<QVariant> &answer)
{
    if (answer) {
        return {};
    }
    const QString reason = answer.error().details.value(0);
    if (reason.contains("not mounted"_L1) || reason.contains("not unlocked"_L1) || reason.contains("No such"_L1) || reason.contains("Unknown object"_L1)
        || reason.contains("No such interface"_L1)) {
        return {};
    }
    return fail(answer.error());
}

} // namespace

Result<QString> setUpLoop(int file, qint64 offset, qint64 size)
{
    // No partitions are looked for inside, and the desktop does not take it for a new stick.
    const QVariantMap options{{u"offset"_s, QVariant::fromValue(static_cast<qulonglong>(offset))},
                              {u"size"_s, QVariant::fromValue(static_cast<qulonglong>(size))},
                              {u"no-part-scan"_s, true}};
    const Result<QVariant> device = call(u"/org/freedesktop/UDisks2/Manager"_s,
                                         "org.freedesktop.UDisks2.Manager"_L1,
                                         u"LoopSetup"_s,
                                         {QVariant::fromValue(QDBusUnixFileDescriptor(file)), options},
                                         LongTimeoutMs);
    if (!device) {
        return fail(device.error());
    }
    return device->value<QDBusObjectPath>().path();
}

Result<QString> unlock(const QString &device, const QByteArray &key, bool isFile)
{
    QVariantMap options;
    if (isFile) {
        options.insert(u"keyfile_contents"_s, key);
    }
    const Result<QVariant> clear = call(device, Encrypted, u"Unlock"_s, {isFile ? QString() : QString::fromUtf8(key), options}, LongTimeoutMs);
    if (!clear) {
        const QString reason = clear.error().details.value(0);
        // cryptsetup before 2.8 has no way to use the key that is on the disk itself.
        if (reason.contains("Operation not supported"_L1)) {
            return fail(ErrorCode::Failure,
                        i18n("The cryptsetup of this computer cannot open this partition. For BitLocker without a password it takes version 2.8."),
                        {reason});
        }
        if (clear.error().code == ErrorCode::Failure) {
            return fail(ErrorCode::Password, i18n("The key does not open the partition."), {reason});
        }
        return fail(clear.error());
    }
    return clear->value<QDBusObjectPath>().path();
}

QString contentOf(const QString &device)
{
    // UDisks tells it when udev has looked, which is a moment later.
    const QDeadlineTimer deadline(10000);
    while (true) {
        const QString type = property(device, Block, u"IdType"_s).toString();
        if (!type.isEmpty() || deadline.hasExpired()) {
            return type;
        }
        QThread::msleep(50);
    }
}

bool isTwin(const QString &device)
{
    const Objects all = objects();
    const QString uuid = all.value(QDBusObjectPath(device)).value(QString(Block)).value(u"IdUUID"_s).toString();
    if (uuid.isEmpty()) {
        return false;
    }
    for (auto it = all.cbegin(); it != all.cend(); ++it) {
        if (it.key().path() != device && it.value().value(QString(Block)).value(u"IdUUID"_s).toString() == uuid
            && isMounted(it.value().value(QString(Filesystem)).value(u"MountPoints"_s))) {
            return true;
        }
    }
    return false;
}

Result<QString> mount(const QString &device)
{
    const Result<QVariant> folder = call(device, Filesystem, u"Mount"_s, {QVariantMap{{u"options"_s, u"ro,nosuid,nodev,noexec"_s}}}, LongTimeoutMs);
    if (!folder) {
        return fail(folder.error());
    }
    return folder->toString();
}

Status unmount(const QString &device, bool force)
{
    return done(call(device, Filesystem, u"Unmount"_s, {QVariantMap{{u"force"_s, force}}}));
}

Status lock(const QString &device)
{
    return done(call(device, Encrypted, u"Lock"_s, {QVariantMap()}));
}

Status removeLoop(const QString &device)
{
    return done(call(device, Loop, u"Delete"_s, {QVariantMap()}));
}

} // namespace PlasmaVm::Udisks
