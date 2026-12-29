// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/systemd.h"

#include "lifecycle/systemd_p.h"
#include "util/process.h"

#include <KLocalizedString>

#include <QCoreApplication>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusUnixFileDescriptor>
#include <QDBusVariant>
#include <QDeadlineTimer>
#include <QEventLoop>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <cstddef>
#include <limits>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

// ---------------------------------------------------------------------------------------
// D-Bus types of the StartTransientUnit call
// ---------------------------------------------------------------------------------------

QDBusArgument &operator<<(QDBusArgument &argument, const SystemdProperty &property)
{
    argument.beginStructure();
    argument << property.name << property.value;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, SystemdProperty &property)
{
    argument.beginStructure();
    argument >> property.name >> property.value;
    argument.endStructure();
    return argument; // NOLINT(bugprone-return-const-ref-from-parameter): QtDBus requires this signature
}

QDBusArgument &operator<<(QDBusArgument &argument, const SystemdExecCommand &command)
{
    argument.beginStructure();
    argument << command.path << command.arguments << command.ignoreFailure;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, SystemdExecCommand &command)
{
    argument.beginStructure();
    argument >> command.path >> command.arguments >> command.ignoreFailure;
    argument.endStructure();
    return argument; // NOLINT(bugprone-return-const-ref-from-parameter): QtDBus requires this signature
}

QDBusArgument &operator<<(QDBusArgument &argument, const SystemdAuxUnit &unit)
{
    argument.beginStructure();
    argument << unit.name << unit.properties;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, SystemdAuxUnit &unit)
{
    argument.beginStructure();
    argument >> unit.name >> unit.properties;
    argument.endStructure();
    return argument; // NOLINT(bugprone-return-const-ref-from-parameter): QtDBus requires this signature
}

QDBusArgument &operator<<(QDBusArgument &argument, const SystemdUnitListEntry &entry)
{
    argument.beginStructure();
    argument << entry.name << entry.description << entry.loadState << entry.activeState << entry.subState << entry.following << entry.path << entry.jobId
             << entry.jobType << entry.jobPath;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, SystemdUnitListEntry &entry)
{
    argument.beginStructure();
    argument >> entry.name >> entry.description >> entry.loadState >> entry.activeState >> entry.subState >> entry.following >> entry.path >> entry.jobId
        >> entry.jobType >> entry.jobPath;
    argument.endStructure();
    return argument; // NOLINT(bugprone-return-const-ref-from-parameter): QtDBus requires this signature
}

QDBusArgument &operator<<(QDBusArgument &argument, const BindPath &path)
{
    argument.beginStructure();
    argument << path.source << path.destination << path.ignoreAbsent << path.flags;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, BindPath &path)
{
    argument.beginStructure();
    argument >> path.source >> path.destination >> path.ignoreAbsent >> path.flags;
    argument.endStructure();
    return argument; // NOLINT(bugprone-return-const-ref-from-parameter): QtDBus requires this signature
}

QDBusArgument &operator<<(QDBusArgument &argument, const TemporaryFolder &folder)
{
    argument.beginStructure();
    argument << folder.path << folder.options;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, TemporaryFolder &folder)
{
    argument.beginStructure();
    argument >> folder.path >> folder.options;
    argument.endStructure();
    return argument; // NOLINT(bugprone-return-const-ref-from-parameter): QtDBus requires this signature
}

QDBusArgument &operator<<(QDBusArgument &argument, const SystemdFilter &filter)
{
    argument.beginStructure();
    argument << filter.isAllowList << filter.names;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, SystemdFilter &filter)
{
    argument.beginStructure();
    argument >> filter.isAllowList >> filter.names;
    argument.endStructure();
    return argument; // NOLINT(bugprone-return-const-ref-from-parameter): QtDBus requires this signature
}

void SystemdJobWatcher::onJobRemoved(uint id, const QDBusObjectPath &job, const QString &unit, const QString &result)
{
    Q_UNUSED(id)
    Q_UNUSED(unit)
    m_results.insert(job.path(), result);
    Q_EMIT jobFinished();
}

namespace
{

constexpr QLatin1StringView Service("org.freedesktop.systemd1");
constexpr QLatin1StringView ManagerPath("/org/freedesktop/systemd1");
constexpr QLatin1StringView ManagerInterface("org.freedesktop.systemd1.Manager");
constexpr QLatin1StringView PropertiesInterface("org.freedesktop.DBus.Properties");
constexpr QLatin1StringView NoSuchUnitError("org.freedesktop.systemd1.NoSuchUnit");
constexpr QLatin1StringView UnitExistsError("org.freedesktop.systemd1.UnitExists");

constexpr int CallTimeoutMs = 25000;

void registerTypes()
{
    static bool registered = false;
    if (registered) {
        return;
    }
    registered = true;
    qDBusRegisterMetaType<SystemdProperty>();
    qDBusRegisterMetaType<QList<SystemdProperty>>();
    qDBusRegisterMetaType<SystemdExecCommand>();
    qDBusRegisterMetaType<QList<SystemdExecCommand>>();
    qDBusRegisterMetaType<SystemdAuxUnit>();
    qDBusRegisterMetaType<QList<SystemdAuxUnit>>();
    qDBusRegisterMetaType<SystemdUnitListEntry>();
    qDBusRegisterMetaType<QList<SystemdUnitListEntry>>();
    qDBusRegisterMetaType<BindPath>();
    qDBusRegisterMetaType<BindPaths>();
    qDBusRegisterMetaType<TemporaryFolder>();
    qDBusRegisterMetaType<TemporaryFolders>();
    qDBusRegisterMetaType<SystemdFilter>();
}

QDBusConnection bus()
{
    registerTypes();
    return QDBusConnection::sessionBus();
}

QDBusMessage managerCall(const QString &method, const QVariantList &arguments = {})
{
    QDBusMessage message = QDBusMessage::createMethodCall(QString(Service), QString(ManagerPath), QString(ManagerInterface), method);
    message.setArguments(arguments);
    return message;
}

Error callError(const QDBusMessage &reply)
{
    return Error{ErrorCode::Failure, i18n("The systemd user manager reported: %1", reply.errorMessage()), {reply.errorName()}};
}

SystemdProperty property(const QString &name, const QVariant &value)
{
    return SystemdProperty{name, QDBusVariant(value)};
}

QVariant execCommands(const QStringList &command)
{
    QList<SystemdExecCommand> commands;
    if (!command.isEmpty()) {
        commands.append(SystemdExecCommand{command.constFirst(), command, false});
    }
    return QVariant::fromValue(commands);
}

/// Microseconds of processor time in each second.
SystemdProperty cpuLimit(int percent)
{
    const qulonglong time = percent == 0 ? std::numeric_limits<qulonglong>::max() : static_cast<qulonglong>(percent) * 10000ULL;
    return property(u"CPUQuotaPerSecUSec"_s, QVariant::fromValue<qulonglong>(time));
}

/// One bit for each processor, the lowest number first.
QByteArray cpuBits(const QList<int> &cpus)
{
    QByteArray bits;
    for (const int number : cpus) {
        const qsizetype byte = number / 8;
        if (bits.size() <= byte) {
            bits.append(byte + 1 - bits.size(), '\0');
        }
        bits[byte] = static_cast<char>(static_cast<uchar>(bits.at(byte)) | (1U << (static_cast<unsigned>(number) % 8U)));
    }
    return bits;
}

QList<SystemdProperty> closedOff(const ClosedOff &wanted)
{
    // An empty file system, with in it only what is bound there. What a distribution does not have is left out.
    BindPaths readable;
    for (const QString &path : {u"/usr"_s, u"/lib"_s, u"/lib64"_s, u"/bin"_s, u"/etc/ld.so.cache"_s}) {
        readable.append(BindPath{path, path, true, static_cast<qulonglong>(MS_REC)});
    }
    for (const QString &path : wanted.readable) {
        readable.append(BindPath{path, path, false, static_cast<qulonglong>(MS_REC)});
    }
    QList<SystemdProperty> properties{
        property(u"TemporaryFileSystem"_s, QVariant::fromValue(TemporaryFolders{{u"/"_s, u"ro"_s}})),
        property(u"BindReadOnlyPaths"_s, QVariant::fromValue(readable)),
        property(u"MountAPIVFS"_s, true),
        property(u"PrivateDevices"_s, true),
        property(u"PrivateNetwork"_s, true),
        property(u"PrivateUsers"_s, true),
        property(u"PrivateIPC"_s, true),
        property(u"NoNewPrivileges"_s, true),
        property(u"CapabilityBoundingSet"_s, QVariant::fromValue<qulonglong>(0)),
        property(u"RestrictNamespaces"_s, QVariant::fromValue<qulonglong>(0)),
        property(u"LockPersonality"_s, true),
        property(u"MemoryDenyWriteExecute"_s, true),
        property(u"RestrictAddressFamilies"_s, QVariant::fromValue(SystemdFilter{true, {u"AF_UNIX"_s}})),
        property(u"SystemCallFilter"_s, QVariant::fromValue(SystemdFilter{true, {u"@system-service"_s}})),
        property(u"SystemCallArchitectures"_s, QStringList{u"native"_s}),
        property(u"MemoryMax"_s, QVariant::fromValue(static_cast<qulonglong>(wanted.memoryBytes))),
        property(u"MemorySwapMax"_s, QVariant::fromValue<qulonglong>(0)),
        property(u"TasksMax"_s, QVariant::fromValue<qulonglong>(64)),
    };
    if (!wanted.writable.isEmpty()) {
        properties.append(property(u"BindPaths"_s, QVariant::fromValue(BindPaths{{wanted.writable, wanted.writable, false, static_cast<qulonglong>(MS_REC)}})));
    }
    return properties;
}

QList<SystemdProperty> unitProperties(const UnitSpec &spec)
{
    QList<SystemdProperty> properties;
    properties.append(property(u"Description"_s, spec.description));
    properties.append(property(u"Type"_s, spec.remains ? u"oneshot"_s : (spec.notifies ? u"notify"_s : u"exec"_s)));
    properties.append(property(u"ExecStart"_s, execCommands(spec.execStart)));
    if (!spec.execStop.isEmpty()) {
        properties.append(property(u"ExecStop"_s, execCommands(spec.execStop)));
    }
    if (!spec.execStopPost.isEmpty()) {
        properties.append(property(u"ExecStopPost"_s, execCommands(spec.execStopPost)));
    }
    if (!spec.companions.isEmpty()) {
        // Not "Requires": a companion that ends must not take the VM with it.
        QStringList names;
        for (const UnitSpec &companion : spec.companions) {
            names.append(companion.name);
        }
        properties.append(property(u"Wants"_s, names));
        properties.append(property(u"After"_s, names));
    }
    if (!spec.partOf.isEmpty()) {
        // "Before" is for the end: the network card of a VM has to work until the VM has stopped.
        properties.append(property(u"BindsTo"_s, QStringList{spec.partOf}));
        properties.append(property(u"Before"_s, QStringList{spec.partOf}));
    }
    if (!spec.environment.isEmpty()) {
        properties.append(property(u"Environment"_s, spec.environment));
    }
    if (spec.standardInput >= 0) {
        properties.append(property(u"StandardInputFileDescriptor"_s, QVariant::fromValue(QDBusUnixFileDescriptor(spec.standardInput))));
    }
    if (spec.cpuLimitPercent != 0) {
        properties.append(cpuLimit(spec.cpuLimitPercent));
    }
    if (!spec.cpus.isEmpty()) {
        properties.append(property(u"CPUAffinity"_s, cpuBits(spec.cpus)));
    }
    if (spec.remains) {
        properties.append(property(u"RemainAfterExit"_s, true));
    }
    if (spec.shared) {
        properties.append(property(u"StopWhenUnneeded"_s, true));
        properties.append(property(u"Restart"_s, u"on-failure"_s));
    }
    properties.append(property(u"TimeoutStopUSec"_s, QVariant::fromValue<qulonglong>(static_cast<qulonglong>(spec.timeoutStopSec) * 1000000ULL)));
    properties.append(property(u"KillMode"_s, u"control-group"_s));
    properties.append(property(u"CollectMode"_s, u"inactive-or-failed"_s));
    properties.append(property(u"UMask"_s, QVariant::fromValue<uint>(spec.fileMask)));
    if (!spec.workingDirectory.isEmpty()) {
        properties.append(property(u"WorkingDirectory"_s, spec.workingDirectory));
    }
    if (!spec.slice.isEmpty()) {
        properties.append(property(u"Slice"_s, spec.slice));
    }
    if (spec.closedOff) {
        properties += closedOff(*spec.closedOff);
    }
    return properties;
}

/// Runs a manager call that returns a job path and waits until that job is removed.
Status runJob(const QDBusMessage &call, int timeoutMs, bool missingUnitIsSuccess)
{
    QDBusConnection connection = bus();
    if (!connection.isConnected()) {
        return fail(ErrorCode::Preflight, i18n("The session bus is not reachable, so the systemd user manager cannot be used."));
    }
    // Job signals are only sent to subscribed clients. The watcher is connected before
    // the call so that a job finishing immediately is not missed.
    connection.call(managerCall(u"Subscribe"_s), QDBus::Block, CallTimeoutMs);
    SystemdJobWatcher watcher;
    // Without spaces, as Qt compares it.
    // clang-format off
    const char *finished = SLOT(onJobRemoved(uint,QDBusObjectPath,QString,QString));
    // clang-format on
    connection.connect(QString(Service), QString(ManagerPath), QString(ManagerInterface), u"JobRemoved"_s, &watcher, finished);

    const QDBusMessage reply = connection.call(call, QDBus::Block, CallTimeoutMs);
    if (reply.type() == QDBusMessage::ErrorMessage) {
        if (missingUnitIsSuccess && reply.errorName() == NoSuchUnitError) {
            return {};
        }
        return fail(callError(reply));
    }
    const QString jobPath = reply.arguments().value(0).value<QDBusObjectPath>().path();
    if (jobPath.isEmpty()) {
        return fail(ErrorCode::Protocol, i18n("The systemd user manager gave an unexpected answer."));
    }

    const QDeadlineTimer deadline(timeoutMs);
    while (!watcher.results().contains(jobPath)) {
        if (deadline.hasExpired()) {
            return fail(ErrorCode::Timeout, i18n("The systemd user manager did not finish the request in time."));
        }
        QEventLoop loop;
        QObject::connect(&watcher, &SystemdJobWatcher::jobFinished, &loop, &QEventLoop::quit);
        QTimer::singleShot(static_cast<int>(std::min<qint64>(deadline.remainingTime(), 200)), &loop, &QEventLoop::quit);
        loop.exec();
    }
    const QString result = watcher.results().value(jobPath);
    if (result != u"done"_s) {
        return fail(ErrorCode::Failure, i18n("The systemd user manager could not complete the request (%1).", result));
    }
    return {};
}

} // namespace

namespace Systemd
{

void notifyReady()
{
    const QByteArray path = qgetenv("NOTIFY_SOCKET");
    sockaddr_un address{};
    if (path.isEmpty() || static_cast<std::size_t>(path.size()) >= sizeof(address.sun_path)) {
        return;
    }
    address.sun_family = AF_UNIX;
    std::ranges::copy(path, std::begin(address.sun_path));
    if (path.startsWith('@')) {
        address.sun_path[0] = '\0';
    }
    const int socket = ::socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (socket < 0) {
        return;
    }
    const auto length = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + static_cast<std::size_t>(path.size()));
    constexpr QByteArrayView Message("READY=1");
    (void)::sendto(socket, Message.data(), static_cast<std::size_t>(Message.size()), MSG_NOSIGNAL, reinterpret_cast<const sockaddr *>(&address), length);
    ::close(socket);
}

Status available()
{
    QDBusConnection connection = bus();
    if (!connection.isConnected()) {
        return fail(ErrorCode::Preflight, i18n("The session bus is not reachable."));
    }
    QDBusMessage call = QDBusMessage::createMethodCall(QString(Service), QString(ManagerPath), QString(PropertiesInterface), u"Get"_s);
    call.setArguments({QString(ManagerInterface), u"Version"_s});
    const QDBusMessage reply = connection.call(call, QDBus::Block, 5000);
    if (reply.type() == QDBusMessage::ErrorMessage) {
        return fail(ErrorCode::Preflight, i18n("The systemd user manager does not answer: %1", reply.errorMessage()));
    }
    return {};
}

Status startTransient(const UnitSpec &spec, int timeoutMs)
{
    if (spec.execStart.isEmpty()) {
        return fail(ErrorCode::Failure, i18n("Internal error: a unit needs a command."));
    }
    // A companion can come or go between looking and starting, in which case systemd refuses the
    // whole request.
    constexpr int Attempts = 10;
    for (int attempt = 1;; ++attempt) {
        QList<SystemdAuxUnit> missing;
        for (const UnitSpec &companion : spec.companions) {
            const Result<UnitState> present = state(companion.name);
            if (!present) {
                return fail(present.error());
            }
            if (*present == UnitState::Absent) {
                missing.append(SystemdAuxUnit{companion.name, unitProperties(companion)});
            }
        }
        const QVariantList arguments{
            spec.name,
            u"fail"_s,
            QVariant::fromValue(unitProperties(spec)),
            QVariant::fromValue(missing),
        };
        Status started = runJob(managerCall(u"StartTransientUnit"_s, arguments), timeoutMs, false);
        if (started || spec.companions.isEmpty() || attempt == Attempts || !started.error().details.contains(UnitExistsError)) {
            return started;
        }
        QThread::msleep(200);
    }
}

Result<UnitState> state(const QString &unit)
{
    QDBusConnection connection = bus();
    if (!connection.isConnected()) {
        return fail(ErrorCode::Preflight, i18n("The session bus is not reachable."));
    }
    const QDBusMessage unitReply = connection.call(managerCall(u"GetUnit"_s, {unit}), QDBus::Block, CallTimeoutMs);
    if (unitReply.type() == QDBusMessage::ErrorMessage) {
        if (unitReply.errorName() == NoSuchUnitError) {
            return UnitState::Absent;
        }
        return fail(callError(unitReply));
    }
    const QString unitPath = unitReply.arguments().value(0).value<QDBusObjectPath>().path();
    QDBusMessage call = QDBusMessage::createMethodCall(QString(Service), unitPath, QString(PropertiesInterface), u"Get"_s);
    call.setArguments({u"org.freedesktop.systemd1.Unit"_s, u"ActiveState"_s});
    const QDBusMessage reply = connection.call(call, QDBus::Block, CallTimeoutMs);
    if (reply.type() == QDBusMessage::ErrorMessage) {
        // The unit can disappear between the two calls.
        return UnitState::Absent;
    }
    const QString text = reply.arguments().value(0).value<QDBusVariant>().variant().toString();
    if (text == u"active"_s || text == u"reloading"_s) {
        return UnitState::Active;
    }
    if (text == u"activating"_s) {
        return UnitState::Activating;
    }
    if (text == u"deactivating"_s) {
        return UnitState::Deactivating;
    }
    if (text == u"failed"_s) {
        return UnitState::Failed;
    }
    return UnitState::Inactive;
}

Result<Place> place(const QString &unit)
{
    QDBusConnection connection = bus();
    const QDBusMessage unitReply = connection.call(managerCall(u"GetUnit"_s, {unit}), QDBus::Block, CallTimeoutMs);
    if (unitReply.type() == QDBusMessage::ErrorMessage) {
        return fail(callError(unitReply));
    }
    const QString unitPath = unitReply.arguments().value(0).value<QDBusObjectPath>().path();
    const auto read = [&connection, &unitPath](const QString &name) {
        QDBusMessage call = QDBusMessage::createMethodCall(QString(Service), unitPath, QString(PropertiesInterface), u"Get"_s);
        call.setArguments({u"org.freedesktop.systemd1.Service"_s, name});
        const QDBusMessage reply = connection.call(call, QDBus::Block, CallTimeoutMs);
        return reply.type() == QDBusMessage::ErrorMessage ? QVariant() : reply.arguments().value(0).value<QDBusVariant>().variant();
    };
    Place found{read(u"MainPID"_s).toLongLong(), read(u"ControlGroup"_s).toString()};
    if (found.mainPid <= 0 || !found.controlGroup.startsWith(u'/')) {
        return fail(ErrorCode::WrongState, i18n("The service %1 does not run.", unit));
    }
    return found;
}

Status stop(const QString &unit, int timeoutMs)
{
    return runJob(managerCall(u"StopUnit"_s, {unit, u"replace"_s}), timeoutMs, true);
}

Status setCpuLimit(const QString &unit, int percent)
{
    QDBusConnection connection = bus();
    if (!connection.isConnected()) {
        return fail(ErrorCode::Preflight, i18n("The session bus is not reachable."));
    }
    // Only for this run: the next start takes it from the settings.
    const QVariantList arguments{unit, true, QVariant::fromValue(QList<SystemdProperty>{cpuLimit(percent)})};
    const QDBusMessage reply = connection.call(managerCall(u"SetUnitProperties"_s, arguments), QDBus::Block, CallTimeoutMs);
    return reply.type() == QDBusMessage::ErrorMessage ? Status(fail(callError(reply))) : Status{};
}

Status kill(const QString &unit)
{
    QDBusConnection connection = bus();
    if (!connection.isConnected()) {
        return fail(ErrorCode::Preflight, i18n("The session bus is not reachable."));
    }
    constexpr int SigKill = 9;
    const QDBusMessage reply = connection.call(managerCall(u"KillUnit"_s, {unit, u"all"_s, SigKill}), QDBus::Block, CallTimeoutMs);
    if (reply.type() == QDBusMessage::ErrorMessage && reply.errorName() != NoSuchUnitError) {
        return fail(callError(reply));
    }
    return {};
}

Result<QStringList> unitsWithPrefix(const QString &prefix)
{
    QDBusConnection connection = bus();
    if (!connection.isConnected()) {
        return fail(ErrorCode::Preflight, i18n("The session bus is not reachable."));
    }
    const QDBusMessage reply = connection.call(managerCall(u"ListUnits"_s), QDBus::Block, CallTimeoutMs);
    if (reply.type() == QDBusMessage::ErrorMessage) {
        return fail(callError(reply));
    }
    QStringList names;
    const auto entries = qdbus_cast<QList<SystemdUnitListEntry>>(reply.arguments().value(0));
    for (const SystemdUnitListEntry &entry : entries) {
        if (entry.name.startsWith(prefix)) {
            names.append(entry.name);
        }
    }
    return names;
}

QStringList journalTail(const QString &unit, const QDateTime &since, int lines)
{
    const QStringList arguments{
        u"--user"_s,
        u"-u"_s,
        unit,
        u"--no-pager"_s,
        u"-o"_s,
        u"cat"_s,
        u"-n"_s,
        QString::number(lines),
        u"--since"_s,
        u'@' + QString::number(since.toSecsSinceEpoch()),
    };
    const Result<ProcessOutput> output = runProcess(u"journalctl"_s, arguments, 10000, 64LL * 1024);
    QStringList result;
    if (!output || output->exitCode != 0) {
        return result;
    }
    const QList<QByteArray> rawLines = output->standardOutput.split('\n');
    for (const QByteArray &rawLine : rawLines) {
        const QString line = QString::fromLocal8Bit(rawLine).trimmed();
        if (!line.isEmpty() && line != u"-- No entries --"_s) {
            result.append(line);
        }
    }
    return result;
}

} // namespace Systemd

} // namespace PlasmaVm
