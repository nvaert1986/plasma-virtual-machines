// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/usage.h"

#include "config/hardware.h"
#include "lifecycle/runningconfig.h"
#include "lifecycle/systemd.h"
#include "qemu/commandline.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QLocalSocket>
#include <QSet>

#include <algorithm>
#include <chrono>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Usage
{

namespace
{

constexpr qint64 MaxText = 64LL * 1024;
constexpr int SwitchTimeoutMs = 500;

/// Files of the kernel say that they have no size.
QByteArray kernelText(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.read(MaxText) : QByteArray();
}

/// The number after a name at the start of a line.
std::optional<qint64> numberAfter(const QByteArray &text, QByteArrayView name)
{
    const QList<QByteArray> lines = text.split('\n');
    for (const QByteArray &line : lines) {
        if (line.size() > name.size() && line.startsWith(name) && line.at(name.size()) == ' ') {
            bool ok = false;
            const qint64 value = line.sliced(name.size() + 1).trimmed().toLongLong(&ok);
            return ok && value >= 0 ? std::optional(value) : std::nullopt;
        }
    }
    return std::nullopt;
}

/// What the switch of an internal network counted. Empty with one of an older version.
QByteArray switchCounters(const QString &socket)
{
    QLocalSocket connection;
    connection.connectToServer(socket, QIODevice::ReadOnly);
    if (!connection.waitForConnected(SwitchTimeoutMs)) {
        return {};
    }
    QByteArray text;
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < SwitchTimeoutMs && text.size() < MaxText) {
        text += connection.read(MaxText);
        if (connection.state() != QLocalSocket::ConnectedState || !connection.waitForReadyRead(SwitchTimeoutMs)) {
            break;
        }
    }
    return text + connection.read(MaxText);
}

/// The interfaces that QEMU has open for cards on a bridge.
QSet<QString> openInterfaces(qint64 pid)
{
    QSet<QString> names;
    const QDir folder(u"/proc/%1/fdinfo"_s.arg(pid));
    const QStringList descriptors = folder.entryList(QDir::Files);
    for (const QString &descriptor : descriptors) {
        if (const QString name = interfaceOf(kernelText(folder.filePath(descriptor))); !name.isEmpty()) {
            names.insert(name);
        }
    }
    return names;
}

} // namespace

std::optional<qint64> processorTime(const QByteArray &cpuStat)
{
    return numberAfter(cpuStat, "usage_usec");
}

qint64 memoryOf(const QByteArray &memoryStat)
{
    return numberAfter(memoryStat, "anon").value_or(0) + numberAfter(memoryStat, "shmem").value_or(0);
}

std::optional<Traffic> cardTraffic(const QByteArray &counters, const QString &cardNumber)
{
    const QList<QByteArray> lines = counters.split('\n');
    for (const QByteArray &line : lines) {
        const QList<QByteArray> parts = line.split(' ');
        if (parts.size() == 3 && parts.at(0) == cardNumber.toLatin1()) {
            bool okOut = false;
            bool okIn = false;
            const Traffic traffic{parts.at(2).toLongLong(&okIn), parts.at(1).toLongLong(&okOut)};
            return okIn && okOut && traffic.in >= 0 && traffic.out >= 0 ? std::optional(traffic) : std::nullopt;
        }
    }
    return std::nullopt;
}

QString interfaceOf(const QByteArray &fdInfo)
{
    const QList<QByteArray> lines = fdInfo.split('\n');
    for (const QByteArray &line : lines) {
        if (line.startsWith("iff:")) {
            const QString name = QString::fromLatin1(line.sliced(4).trimmed());
            return name.contains(u'/') || name.startsWith(u'.') ? QString() : name;
        }
    }
    return {};
}

Traffic diskTraffic(const QJsonValue &blockStats)
{
    Traffic sum;
    const QJsonArray devices = blockStats.toArray();
    for (const auto &device : devices) {
        const QJsonObject stats = device.toObject().value("stats"_L1).toObject();
        sum.in += std::max<qint64>(stats.value("rd_bytes"_L1).toInteger(), 0);
        sum.out += std::max<qint64>(stats.value("wr_bytes"_L1).toInteger(), 0);
    }
    return sum;
}

std::optional<Point> between(const Counters &before, const Counters &after, int processors)
{
    const qint64 passed = after.atMs - before.atMs;
    const qint64 busy = after.cpuMicroseconds - before.cpuMicroseconds;
    if (passed <= 0 || busy < 0 || processors <= 0) {
        return std::nullopt;
    }
    Point point;
    point.atMs = after.atMs;
    const auto milliseconds = static_cast<double>(passed);
    // QEMU has some work of its own beside that of the processors.
    point.processor = std::min(static_cast<double>(busy) / 1000.0 / milliseconds / processors, 1.0);
    point.memoryBytes = after.memoryBytes;
    const auto rate = [milliseconds](const std::optional<Traffic> &one, const std::optional<Traffic> &two) -> std::optional<Point::Rate> {
        // Less than before: a card or a disk was taken out.
        if (!one || !two || two->in < one->in || two->out < one->out) {
            return std::nullopt;
        }
        return Point::Rate{static_cast<double>(two->in - one->in) * 1000.0 / milliseconds, static_cast<double>(two->out - one->out) * 1000.0 / milliseconds};
    };
    // Card by card: one that was not counted the last time would bring all its traffic at once.
    for (auto card = after.network.constBegin(); card != after.network.constEnd(); ++card) {
        const auto last = before.network.constFind(card.key());
        if (last == before.network.constEnd()) {
            continue;
        }
        if (const std::optional<Point::Rate> one = rate(*last, *card)) {
            const Point::Rate sum = point.network.value_or(Point::Rate{});
            point.network = Point::Rate{sum.in + one->in, sum.out + one->out};
        }
    }
    point.disk = rate(before.disk, after.disk);
    return point;
}

Result<Counters> read(const QUuid &vm)
{
    const Result<Systemd::Place> place = Systemd::place(Paths::unitName(vm));
    if (!place) {
        return fail(place.error());
    }
    Counters counters;
    const QString group = u"/sys/fs/cgroup"_s + place->controlGroup;
    const std::optional<qint64> time = processorTime(kernelText(group + u"/cpu.stat"_s));
    counters.atMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (!time) {
        return fail(ErrorCode::Io, i18n("The use of the processor cannot be read."));
    }
    counters.cpuMicroseconds = *time;
    counters.memoryBytes = memoryOf(kernelText(group + u"/memory.stat"_s));

    const Result<QString> runtime = Paths::runtimeDir(vm);
    if (!runtime) {
        return counters;
    }
    const QString &runtimeDir = *runtime;
    const Result<RunningConfig> running = RunningConfig::load(runtimeDir);
    if (!running) {
        return counters;
    }
    const VmConfig &config = running->config;
    if (std::ranges::any_of(config.nics, [](const NicConfig &nic) {
            return nic.backend == NicBackend::Bridge;
        })) {
        const QSet<QString> interfaces = openInterfaces(place->mainPid);
        for (const QString &name : interfaces) {
            const QString folder = u"/sys/class/net/"_s + name + u"/statistics/"_s;
            // What this computer sends there is what the guest receives.
            counters.network.insert(name, Traffic{kernelText(folder + u"tx_bytes"_s).trimmed().toLongLong(), kernelText(folder + u"rx_bytes"_s).trimmed().toLongLong()});
        }
    }
    for (const NicConfig &nic : config.nics) {
        if (nic.backend == NicBackend::Passt) {
            counters.uncountedCards = true;
        } else if (nic.backend == NicBackend::Internal) {
            const QByteArray text = switchCounters(CommandLine::countersSocket(runtimeDir, nic.network));
            if (const std::optional<Traffic> traffic = cardTraffic(text, CommandLine::cardNumber(vm, nic.id))) {
                counters.network.insert(nic.id, *traffic);
            }
        }
    }
    return counters;
}

} // namespace PlasmaVm::Usage
