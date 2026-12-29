// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "host/diskaccess.h"

#include "host/physicaldisks.h"

#include <KLocalizedString>

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusUnixFileDescriptor>
#include <QDir>
#include <QScopeGuard>

#include <fcntl.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace PlasmaVm::DiskAccess
{

namespace
{

constexpr QLatin1StringView Service("org.freedesktop.UDisks2");
constexpr int CallTimeoutMs = 25000;

QDBusConnection bus()
{
    const QString address = qEnvironmentVariable("PLASMA_VM_UDISKS_BUS");
    return address.isEmpty() ? QDBusConnection::systemBus() : QDBusConnection::connectToBus(address, u"plasma-vm-udisks"_s);
}

Error callError(const QDBusMessage &reply)
{
    const QString name = reply.errorName();
    const QString text = reply.errorMessage();
    if (name.contains("NotAuthorized"_L1)) {
        return Error{ErrorCode::Failure, i18n("Without the password the disk cannot be used."), {text}};
    }
    if (name == "org.freedesktop.DBus.Error.ServiceUnknown"_L1) {
        return Error{ErrorCode::Failure, i18n("UDisks is not installed or does not run. It is needed for physical disks."), {text}};
    }
    if (name == "org.freedesktop.DBus.Error.NoReply"_L1 || name == "org.freedesktop.DBus.Error.Timeout"_L1) {
        return Error{ErrorCode::Timeout, i18n("UDisks did not open the disk in time."), {text}};
    }
    return Error{ErrorCode::Failure, i18n("UDisks could not open the disk. It may be in use by this computer or by another virtual machine."), {text}};
}

/// Compares the open file with what the configuration says about the disk.
Status checkOpened(int file, const PhysicalDiskFile &wanted)
{
    const HostUse::Source source = HostUse::thisComputer();
    DiskConfig config;
    config.file = wanted.device;
    config.readOnly = wanted.readOnly;
    config.physical = wanted.identity;
    const Result<PhysicalDisks::Disk> disk = PhysicalDisks::check(config, PhysicalDisks::read(source));
    if (!disk) {
        return fail(disk.error());
    }
    struct stat status{};
    if (::fstat(file, &status) != 0) {
        return fail(ErrorCode::Io, i18n("The open disk cannot be read."));
    }
    qint64 size = status.st_size;
    bool same = true;
    if (S_ISBLK(status.st_mode)) {
        quint64 bytes = 0;
        same = ::ioctl(file, BLKGETSIZE64, &bytes) == 0;
        size = static_cast<qint64>(bytes);
        const QString number = u"%1:%2"_s.arg(major(status.st_rdev)).arg(minor(status.st_rdev));
        same = same && number == HostUse::readLine(QDir(source.root).filePath(u"sys/class/block/%1/dev"_s.arg(disk->name)));
    } else {
        // Only the invented computer of a test has files as disks.
        same = S_ISREG(status.st_mode) && source.root != u"/"_s;
    }
    if (!same || size != wanted.identity.sizeBytes) {
        return fail(ErrorCode::Failure, i18n("UDisks opened another disk than %1.", wanted.device));
    }
    return {};
}

} // namespace

Result<int> open(const PhysicalDiskFile &disk)
{
    QDBusConnection connection = bus();
    if (!connection.isConnected()) {
        return fail(ErrorCode::Failure, i18n("The system bus is not reachable, so UDisks cannot open the disk."));
    }
    QDBusMessage resolve = QDBusMessage::createMethodCall(QString(Service), u"/org/freedesktop/UDisks2/Manager"_s, u"org.freedesktop.UDisks2.Manager"_s, u"ResolveDevice"_s);
    resolve.setArguments({QVariantMap{{u"path"_s, QVariant(disk.device)}}, QVariantMap()});
    const QDBusMessage resolved = connection.call(resolve, QDBus::Block, CallTimeoutMs);
    if (resolved.type() == QDBusMessage::ErrorMessage) {
        return fail(callError(resolved));
    }
    const auto paths = qdbus_cast<QList<QDBusObjectPath>>(resolved.arguments().value(0));
    if (paths.size() != 1) {
        return fail(ErrorCode::NotFound, i18n("The physical disk %1 is not connected.", disk.device));
    }

    QDBusMessage call = QDBusMessage::createMethodCall(QString(Service), paths.constFirst().path(), u"org.freedesktop.UDisks2.Block"_s, u"OpenDevice"_s);
    call.setArguments({disk.readOnly ? u"r"_s : u"rw"_s, QVariantMap{{u"flags"_s, QVariant(O_EXCL | (disk.direct ? O_DIRECT : 0))}}});
    call.setInteractiveAuthorizationAllowed(true);
    const QDBusMessage opened = connection.call(call, QDBus::Block, PasswordTimeoutMs);
    if (opened.type() == QDBusMessage::ErrorMessage) {
        return fail(callError(opened));
    }
    const auto received = opened.arguments().value(0).value<QDBusUnixFileDescriptor>();
    const int file = received.isValid() ? ::fcntl(received.fileDescriptor(), F_DUPFD_CLOEXEC, 0) : -1;
    if (file < 0) {
        return fail(ErrorCode::Failure, i18n("UDisks did not give an open disk."));
    }
    auto closer = qScopeGuard([file] {
        ::close(file);
    });
    if (const Status same = checkOpened(file, disk); !same) {
        return fail(same.error());
    }
    closer.dismiss();
    return file;
}

} // namespace PlasmaVm::DiskAccess
