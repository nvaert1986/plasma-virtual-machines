// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "host/qemuprobe.h"

#include "config/hardware.h"
#include "qmp/qmpclient.h"
#include "util/fileio.h"
#include "util/paths.h"
#include "util/process.h"

#include <KLocalizedString>

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSysInfo>
#include <QTimeZone>

#include <algorithm>
#include <csignal>
#include <sys/prctl.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr qint64 MaxCacheBytes = 4LL * 1024 * 1024;
constexpr qsizetype MaxListEntries = 20000;

/// QMP over the standard streams of a QEMU process started for probing.
class ProcessTransport final : public QmpTransport
{
public:
    explicit ProcessTransport(QProcess *process)
        : m_process(process)
    {
    }

    Status send(QByteArrayView data, std::span<const int> descriptors, int timeoutMs) override
    {
        if (!descriptors.empty()) {
            return fail(ErrorCode::Failure, i18n("Internal error: file descriptors cannot be passed to a probe."));
        }
        if (m_process->write(data.constData(), data.size()) != data.size() || !m_process->waitForBytesWritten(timeoutMs)) {
            return fail(ErrorCode::Io, i18n("Cannot talk to QEMU: %1", m_process->errorString()));
        }
        return {};
    }

    Result<ReadResult> receive(int timeoutMs) override
    {
        if (m_process->bytesAvailable() == 0 && !m_process->waitForReadyRead(timeoutMs)) {
            const ReadState state = m_process->state() == QProcess::NotRunning ? ReadState::Closed : ReadState::Timeout;
            return ReadResult{state, {}};
        }
        return ReadResult{ReadState::Data, m_process->readAllStandardOutput()};
    }

private:
    QProcess *m_process;
};

bool isUsableName(const QString &name)
{
    return !name.isEmpty() && name.size() <= 128 && name.isValidUtf16();
}

QStringList readNames(const QJsonValue &value)
{
    QStringList names;
    const QJsonArray array = value.toArray();
    for (const auto &entry : array) {
        const QString name = entry.toObject().value("name"_L1).toString();
        if (isUsableName(name) && names.size() < MaxListEntries) {
            names.append(name);
        }
    }
    names.sort();
    return names;
}

QString cacheFilePath()
{
    return QDir(Paths::cacheDir()).filePath(u"qemu-probe.json"_s);
}

bool canUseKvm()
{
    // For tests: another program that uses the processor for virtual machines may not be disturbed by them (TST-43).
    if (qEnvironmentVariableIsSet("PLASMA_VM_NO_KVM_PROBE")) {
        return false;
    }
    const QFileInfo device(u"/dev/kvm"_s);
    return device.isReadable() && device.isWritable();
}

/// Ends the process on every way out.
auto stopLater(QProcess &process)
{
    return qScopeGuard([&process] {
        if (process.state() != QProcess::NotRunning) {
            process.kill();
            process.waitForFinished(2000);
        }
    });
}

/// Starts QEMU without a guest, and talks to it.
Result<QmpClient> startProbe(QProcess &process, const QString &binary, const QString &machine)
{
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(u"LC_ALL"_s, u"C"_s);
    process.setProcessEnvironment(environment);
    process.setProgram(binary);
    process.setArguments({u"-S"_s, u"-no-user-config"_s, u"-nodefaults"_s, u"-display"_s, u"none"_s, u"-machine"_s, machine, u"-qmp"_s, u"stdio"_s});
    process.setProcessChannelMode(QProcess::SeparateChannels);
    // QEMU does not end when nobody listens to it any more. So when this program crashes or is killed, the kernel ends
    // it. Runs between fork and exec, where only plain system calls are allowed.
    process.setChildProcessModifier([caller = ::getpid()] {
        (void)::prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (::getppid() != caller) {
            ::_exit(1);
        }
    });
    process.start();
    if (!process.waitForStarted(5000)) {
        return fail(ErrorCode::Preflight, i18n("Cannot run %1: %2", binary, process.errorString()));
    }
    Result<QmpClient> client = QmpClient::overTransport(std::make_unique<ProcessTransport>(&process), 10000);
    if (!client) {
        return fail(ErrorCode::Preflight, i18n("QEMU did not answer the capability query."), {client.error().message});
    }
    return client;
}

void endProbe(QProcess &process, QmpClient &client)
{
    // The reply to quit may be lost when QEMU exits first; either outcome is fine.
    (void)client.execute(u"quit"_s, {}, 2000);
    process.waitForFinished(3000);
}

/// Only with KVM does QEMU ask the kernel which functions of Hyper-V there are.
QStringList askHypervFunctions(const QString &binary)
{
    QProcess process;
    const auto stop = stopLater(process);
    Result<QmpClient> client = startProbe(process, binary, u"none,accel=kvm"_s);
    if (!client) {
        return {};
    }
    const Result<QJsonValue> model = client->execute(
        u"query-cpu-model-expansion"_s,
        QJsonObject{{u"type"_s, u"full"_s}, {u"model"_s, QJsonObject{{u"name"_s, u"max"_s}, {u"props"_s, QJsonObject{{u"hv-passthrough"_s, true}}}}}});
    endProbe(process, *client);
    return model ? QemuProbe::readHypervFunctions(*model) : QStringList();
}

QString binaryKey(const QString &binary)
{
    const QFileInfo info(binary);
    // The number changes when the probe asks for more, so older stored results are not used.
    QString key = u"4|"_s + info.canonicalFilePath() + u'|' + QString::number(info.size()) + u'|'
        + QString::number(info.lastModified(QTimeZone::UTC).toMSecsSinceEpoch());
    // What KVM offers of Hyper-V belongs to the kernel.
    key += u'|' + QSysInfo::kernelVersion() + u'|' + QString::number(canUseKvm() ? 1 : 0);
    // Parts that a distribution has in packages of their own come and go without a change of the program.
    const QDir programs = QFileInfo(info.canonicalFilePath()).dir();
    for (const QLatin1StringView folder : {"../lib/qemu"_L1, "../lib64/qemu"_L1, "../lib/x86_64-linux-gnu/qemu"_L1}) {
        const QFileInfo modules(programs.filePath(folder));
        if (modules.isDir()) {
            key += u'|' + QString::number(modules.lastModified(QTimeZone::UTC).toMSecsSinceEpoch());
        }
    }
    return key;
}

} // namespace

bool QemuInfo::hasMachine(const QString &name) const
{
    return std::ranges::any_of(machines, [&name](const MachineType &machine) {
        return machine.name == name;
    });
}

bool QemuInfo::isMachineDeprecated(const QString &name) const
{
    return std::ranges::any_of(machines, [&name](const MachineType &machine) {
        return machine.name == name && machine.deprecated;
    });
}

bool QemuInfo::hasDevice(const QString &name) const
{
    return devices.contains(name);
}

bool QemuInfo::hasNetdev(const QString &name) const
{
    return netdevs.contains(name);
}

bool QemuInfo::hasDbusDisplay() const
{
    return displays.contains(u"dbus"_s);
}

bool QemuInfo::hasPipeWire() const
{
    return audiodevs.contains(u"pipewire"_s);
}

QString QemuInfo::newestMachine(Chipset chipset) const
{
    static const QRegularExpression q35Expression(u"^pc-q35-([0-9]{1,3})\\.([0-9]{1,3})\\z"_s);
    static const QRegularExpression i440fxExpression(u"^pc-i440fx-([0-9]{1,3})\\.([0-9]{1,3})\\z"_s);
    const QRegularExpression &expression = chipset == Chipset::Q35 ? q35Expression : i440fxExpression;
    QString best;
    QVersionNumber bestVersion;
    for (const MachineType &machine : machines) {
        const QRegularExpressionMatch match = expression.match(machine.name);
        if (!match.hasMatch() || machine.deprecated) {
            continue;
        }
        const QVersionNumber candidate(match.captured(1).toInt(), match.captured(2).toInt());
        if (best.isEmpty() || candidate > bestVersion) {
            best = machine.name;
            bestVersion = candidate;
        }
    }
    return best;
}

QByteArray QemuInfo::toJson() const
{
    QJsonArray machineArray;
    for (const MachineType &machine : machines) {
        machineArray.append(QJsonObject{{u"name"_s, machine.name}, {u"deprecated"_s, machine.deprecated}});
    }
    const QJsonObject root{
        {u"version"_s, version.toString()},
        {u"machines"_s, machineArray},
        {u"devices"_s, QJsonArray::fromStringList(devices)},
        {u"netdevs"_s, QJsonArray::fromStringList(netdevs)},
        {u"displays"_s, QJsonArray::fromStringList(displays)},
        {u"audiodevs"_s, QJsonArray::fromStringList(audiodevs)},
        {u"cpuFunctions"_s, QJsonArray::fromStringList(cpuFunctions)},
        {u"hypervFunctions"_s, QJsonArray::fromStringList(hypervFunctions)},
        {u"spice"_s, hasSpice},
    };
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

Result<QemuInfo> QemuInfo::fromJson(const QByteArray &data)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return fail(ErrorCode::Protocol, i18n("The stored QEMU information is damaged."));
    }
    const QJsonObject root = document.object();
    QemuInfo info;
    info.version = QVersionNumber::fromString(root.value("version"_L1).toString());
    // The last key was added in version 0.13.0; without it QEMU has to be asked again.
    if (info.version.isNull() || !root.contains("spice"_L1)) {
        return fail(ErrorCode::Protocol, i18n("The stored QEMU information is damaged."));
    }
    const QJsonArray machineArray = root.value("machines"_L1).toArray();
    for (const auto &entry : machineArray) {
        const QJsonObject object = entry.toObject();
        const QString name = object.value("name"_L1).toString();
        if (isUsableName(name) && info.machines.size() < MaxListEntries) {
            info.machines.append(MachineType{name, object.value("deprecated"_L1).toBool()});
        }
    }
    const auto readStrings = [](const QJsonValue &value) {
        QStringList strings;
        const QJsonArray array = value.toArray();
        for (const auto &entry : array) {
            const QString text = entry.toString();
            if (isUsableName(text) && strings.size() < MaxListEntries) {
                strings.append(text);
            }
        }
        return strings;
    };
    info.devices = readStrings(root.value("devices"_L1));
    info.netdevs = readStrings(root.value("netdevs"_L1));
    info.displays = readStrings(root.value("displays"_L1));
    info.audiodevs = readStrings(root.value("audiodevs"_L1));
    info.cpuFunctions = readStrings(root.value("cpuFunctions"_L1));
    info.hypervFunctions = readStrings(root.value("hypervFunctions"_L1));
    info.hasSpice = root.value("spice"_L1).toBool();
    return info;
}

namespace QemuProbe
{

QVersionNumber minimumVersion()
{
    return QVersionNumber(10, 0, 0);
}

QStringList readHypervFunctions(const QJsonValue &answer)
{
    const QJsonObject properties = answer.toObject().value("model"_L1).toObject().value("props"_L1).toObject();
    QStringList names;
    const auto allFunctions = Hardware::hypervFunctions();
    for (const Hardware::HypervFunction &function : allFunctions) {
        const QJsonValue value = properties.value(function.name);
        // The one that is not a yes or no is a question to the kernel, which always has an answer.
        if (value.isString() || value.toBool()) {
            names.append(function.name);
        }
    }
    return names;
}

QStringList parseCpuFunctions(const QByteArray &text)
{
    const qsizetype start = text.indexOf("CPUID flags:");
    if (start < 0) {
        return {};
    }
    QStringList names;
    const QList<QByteArray> lines = text.sliced(start).split('\n').sliced(1);
    for (const QByteArray &line : lines) {
        if (!line.startsWith(' ')) {
            break;
        }
        const QStringList words = QString::fromLatin1(line).simplified().split(u' ', Qt::SkipEmptyParts);
        for (const QString &word : words) {
            if (isCpuFeatureName(word) && names.size() < MaxListEntries) {
                names.append(word);
            }
        }
    }
    names.sort();
    names.removeDuplicates();
    return names;
}

QStringList parseHelpList(const QByteArray &text)
{
    static const QRegularExpression nameExpression(u"^[a-z0-9][a-z0-9-]{0,31}\\z"_s);
    QStringList names;
    const QList<QByteArray> lines = text.split('\n');
    for (const QByteArray &rawLine : lines) {
        const QString line = QString::fromLatin1(rawLine).trimmed();
        if (nameExpression.match(line).hasMatch() && names.size() < 256) {
            names.append(line);
        }
    }
    names.sort();
    return names;
}

Result<QemuInfo> run(const QString &binary)
{
    if (binary.isEmpty()) {
        return fail(ErrorCode::Preflight, i18n("QEMU (qemu-system-x86_64) was not found."));
    }

    QProcess process;
    // Whatever happens below, the probe process must not outlive this function.
    const auto stop = stopLater(process);
    Result<QmpClient> client = startProbe(process, binary, u"none"_s);
    if (!client) {
        return fail(client.error());
    }

    QemuInfo info;
    info.version = client->qemuVersion();

    const Result<QJsonValue> machines = client->execute(u"query-machines"_s);
    if (!machines) {
        return fail(ErrorCode::Preflight, i18n("QEMU did not answer the capability query."), {machines.error().message});
    }
    const QJsonArray machineArray = machines->toArray();
    for (const auto &entry : machineArray) {
        const QJsonObject object = entry.toObject();
        const QString name = object.value("name"_L1).toString();
        if (isUsableName(name) && info.machines.size() < MaxListEntries) {
            info.machines.append(MachineType{name, object.value("deprecated"_L1).toBool()});
        }
    }
    std::ranges::sort(info.machines, {}, &MachineType::name);

    const Result<QJsonValue> devices = client->execute(u"qom-list-types"_s, QJsonObject{{u"implements"_s, u"device"_s}, {u"abstract"_s, false}});
    if (!devices) {
        return fail(ErrorCode::Preflight, i18n("QEMU did not answer the capability query."), {devices.error().message});
    }
    info.devices = readNames(*devices);
    if (const Result<QJsonValue> commands = client->execute(u"query-commands"_s)) {
        info.hasSpice = readNames(*commands).contains("query-spice"_L1);
    }

    endProbe(process, *client);

    const Result<ProcessOutput> netdevHelp = runProcess(binary, {u"-netdev"_s, u"help"_s}, 10000);
    if (netdevHelp) {
        info.netdevs = parseHelpList(netdevHelp->standardOutput + netdevHelp->standardError);
    }
    const Result<ProcessOutput> displayHelp = runProcess(binary, {u"-display"_s, u"help"_s}, 10000);
    if (displayHelp) {
        info.displays = parseHelpList(displayHelp->standardOutput + displayHelp->standardError);
    }
    const Result<ProcessOutput> audioHelp = runProcess(binary, {u"-audiodev"_s, u"help"_s}, 10000);
    if (audioHelp) {
        info.audiodevs = parseHelpList(audioHelp->standardOutput + audioHelp->standardError);
    }
    const Result<ProcessOutput> cpuHelp = runProcess(binary, {u"-cpu"_s, u"help"_s}, 10000);
    if (cpuHelp) {
        info.cpuFunctions = parseCpuFunctions(cpuHelp->standardOutput);
    }
    if (canUseKvm()) {
        info.hypervFunctions = askHypervFunctions(binary);
    }
    return info;
}

Result<QemuInfo> cached(const QString &binary)
{
    if (binary.isEmpty()) {
        return fail(ErrorCode::Preflight, i18n("QEMU (qemu-system-x86_64) was not found."));
    }
    const QString key = binaryKey(binary);
    const Result<QByteArray> stored = readFileLimited(cacheFilePath(), MaxCacheBytes);
    if (stored) {
        const QJsonObject root = QJsonDocument::fromJson(*stored).object();
        if (root.value("key"_L1).toString() == key) {
            const Result<QemuInfo> info = QemuInfo::fromJson(QJsonDocument(root.value("info"_L1).toObject()).toJson(QJsonDocument::Compact));
            if (info) {
                return info;
            }
        }
    }

    const Result<QemuInfo> fresh = run(binary);
    if (!fresh) {
        return fresh;
    }
    // A cache that cannot be written only costs time on the next call.
    if (QDir().mkpath(Paths::cacheDir())) {
        const QJsonObject root{{u"key"_s, key}, {u"info"_s, QJsonDocument::fromJson(fresh->toJson()).object()}};
        (void)writeFileAtomic(cacheFilePath(), QJsonDocument(root).toJson(QJsonDocument::Compact));
    }
    return fresh;
}

} // namespace QemuProbe

} // namespace PlasmaVm
