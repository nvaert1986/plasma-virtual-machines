// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/usbcontrol.h"

#include "config/hardware.h"
#include "config/jsonreader.h"
#include "config/vmstore.h"
#include "lifecycle/launchplan.h"
#include "lifecycle/runningconfig.h"
#include "lifecycle/systemd.h"
#include "qemu/commandline.h"
#include "qemu/plugcommands.h"
#include "qmp/qmpclient.h"
#include "registry/localaccess.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QSocketNotifier>
#include <QTimer>

#include <algorithm>
#include <array>
#include <cstdio>
#include <functional>
#include <libudev.h>
#include <memory>
#include <ranges>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace PlasmaVm::UsbControl
{

namespace
{

constexpr int StateVersion = 1;
constexpr qint64 MaxStateBytes = 256LL * 1024;
constexpr int LockTimeoutMs = 15000;
constexpr int QmpTimeoutMs = 10000;
/// After something was plugged in or out: time for the kernel to find the disk of a stick.
constexpr int SettleMs = 700;
/// After something went wrong: the time until the next attempt, which grows.
constexpr int FirstWaitMs = 5000;
constexpr int LastWaitMs = 60000;

QString statePath(const QString &runtimeDir)
{
    return QDir(runtimeDir).filePath(u"usb.json"_s);
}

/// One program at a time gives out USB devices, for all VMs.
Result<FolderLock> lockDevices()
{
    const Result<QString> base = Paths::runtimeBaseDir();
    if (!base) {
        return fail(base.error());
    }
    const QString folder = QDir(*base).filePath(u"usb"_s);
    if (!QDir().mkpath(folder)) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1.", folder));
    }
    return FolderLock::acquire(folder, LockTimeoutMs);
}

QString holderOf(const UsbDevices::Device &device, const QString &exceptDir)
{
    const Result<QString> base = Paths::runtimeBaseDir();
    if (!base) {
        return {};
    }
    const QStringList names = QDir(*base).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &name : names) {
        const QString folder = QDir(*base).filePath(name);
        if (folder == exceptDir) {
            continue;
        }
        const Result<State> state = State::load(folder);
        if (state && std::ranges::contains(state->devices, device.node, &Attached::node)) {
            return state->vmName;
        }
    }
    return {};
}

/// Name of the running VM that has a disk of this device as a physical disk. QEMU has the disk open then,
/// which nothing else here shows.
QString diskHolder(const UsbDevices::Device &device)
{
    const HostUse::Source source = HostUse::thisComputer();
    const QStringList disks = HostUse::disksBelow(HostUse::read(source), device.path);
    QStringList names;
    for (const QString &disk : disks) {
        names += source.udev ? source.udev(disk).value(u"DEVLINKS"_s).split(u' ', Qt::SkipEmptyParts) : QStringList();
    }
    const Result<QString> base = Paths::runtimeBaseDir();
    if (!base || names.isEmpty()) {
        return {};
    }
    const QStringList folders = QDir(*base).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &name : folders) {
        const QString folder = QDir(*base).filePath(name);
        const Result<RunningConfig> running = RunningConfig::load(folder);
        if (running && std::ranges::any_of(running->config.disks, [&names](const DiskConfig &disk) {
                return disk.physical && names.contains(disk.file);
            })) {
            return running->config.name;
        }
    }
    return {};
}

/// The devices of one running VM. The lock is held as long as this exists.
class Session
{
public:
    static Result<Session> open(const QUuid &uuid)
    {
        Result<FolderLock> lock = lockDevices();
        if (!lock) {
            return fail(lock.error());
        }
        const Result<QString> runtimeDir = Paths::runtimeDir(uuid);
        if (!runtimeDir) {
            return fail(runtimeDir.error());
        }
        const QString socket = CommandLine::controlMonitorSocket(*runtimeDir);
        if (!QFileInfo::exists(socket)) {
            return fail(ErrorCode::WrongState, i18n("The virtual machine is not running."));
        }
        Result<QmpClient> client = QmpClient::connectLocked(socket, QmpTimeoutMs);
        if (!client) {
            return fail(client.error());
        }
        Result<RunningConfig> running = RunningConfig::load(*runtimeDir);
        if (!running) {
            return fail(ErrorCode::WrongState, i18n("The virtual machine was started by an older version. Stop it and start it again first."));
        }
        Result<State> state = State::load(*runtimeDir);
        if (!state) {
            return fail(state.error());
        }
        state->vmName = running->config.name;
        Session session(std::move(*lock), *runtimeDir, std::move(*client), std::move(running->config), std::move(*state));
        if (const Status same = session.compare(); !same) {
            return fail(same.error());
        }
        return session;
    }

    /// Takes away what is not plugged in here any more. QEMU keeps such a device otherwise.
    /// Returns the ports they were in.
    QStringList dropGone(const QList<UsbDevices::Device> &present)
    {
        QStringList ports;
        const QList<Attached> devices = state.devices;
        for (const Attached &attached : devices) {
            const auto device = std::ranges::find(present, attached.node, &UsbDevices::Device::node);
            if ((device == present.end() || device->port != attached.port) && remove(attached.id)) {
                ports.append(attached.port);
            }
        }
        return ports;
    }

    State state;

    [[nodiscard]] Status save() const
    {
        return writeFileAtomic(statePath(m_runtimeDir), state.toJson());
    }

    Status add(const UsbDevices::Device &device, const QString &choice)
    {
        const HostUse::Source source = HostUse::thisComputer();
        if (!Hardware::hasUsbController(m_running)) {
            return fail(ErrorCode::WrongState,
                        i18n("The virtual machine has no USB controller. It gets one at its next start, when a USB device or the tablet is switched on in its "
                             "settings."));
        }
        if (const QString other = holderOf(device, m_runtimeDir); !other.isEmpty()) {
            return fail(ErrorCode::Busy, i18n("The virtual machine %1 has %2. Take it back there first.", other, UsbDevices::title(device)));
        }
        if (const QString other = diskHolder(device); !other.isEmpty()) {
            return fail(ErrorCode::Busy, i18n("The virtual machine %1 has %2 as a physical disk.", other, UsbDevices::title(device)));
        }
        if (const QString reason = UsbDevices::inUse(device, HostUse::read(source)); !reason.isEmpty()) {
            return fail(ErrorCode::Busy, reason);
        }
        if (const QString reason = UsbDevices::rightsProblem(device); !reason.isEmpty()) {
            return fail(ErrorCode::Failure, reason);
        }
        const int port = freePort(m_running, state);
        if (port == 0) {
            return fail(ErrorCode::Usage, i18n("All %1 ports of the USB controller of the virtual machine are in use.", Hardware::usbPorts(m_running.input)));
        }
        int number = 0;
        while (std::ranges::contains(state.devices, u"usbhost%1"_s.arg(number), &Attached::id)) {
            ++number;
        }
        const QString id = u"usbhost%1"_s.arg(number);
        const Result<int> file = UsbDevices::openForGuest(device, source);
        if (!file) {
            return fail(file.error());
        }
        const auto closeFile = qScopeGuard([&file] {
            ::close(*file);
        });
        const std::array<int, 1> files{*file};
        const Result<QJsonValue> passed = m_client.execute(u"add-fd"_s, {}, QmpTimeoutMs, files);
        if (!passed) {
            return fail(passed.error());
        }
        const int set = passed->toObject().value("fdset-id"_L1).toInt();
        // QEMU has a copy of its own as soon as it has the device, and lets go of it together with the device.
        const auto forgetFile = qScopeGuard([this, set] {
            (void)m_client.execute(u"remove-fd"_s, {{u"fdset-id"_s, set}}, QmpTimeoutMs);
        });
        const Result<QList<PlugCommand>> commands = PlugCommands::fromArguments(CommandLine::usbDeviceArguments(id, u"/dev/fdset/%1"_s.arg(set), port));
        if (!commands) {
            return fail(commands.error());
        }
        const PlugCommand &command = commands->constFirst();
        if (const Result<QJsonValue> added = m_client.execute(command.command, command.arguments, QmpTimeoutMs); !added) {
            QStringList details{added.error().fullText()};
            if (const QString speed = UsbDevices::speedProblem(device, m_running.input.usbController); !speed.isEmpty()) {
                details.prepend(speed);
            }
            return fail(ErrorCode::Failure, i18n("The virtual machine could not take %1.", UsbDevices::title(device)), details);
        }
        state.devices.append(Attached{id, device.port, device.node, UsbDevices::title(device), port, choice});
        return {};
    }

    Status remove(const QString &id)
    {
        const Result<QJsonValue> removed = m_client.execute(u"device_del"_s, {{u"id"_s, id}}, QmpTimeoutMs);
        if (!removed && !removed.error().fullText().contains("not found"_L1)) {
            return fail(removed.error());
        }
        state.devices.removeIf([&id](const Attached &attached) {
            return attached.id == id;
        });
        return {};
    }

private:
    /// An answer of QEMU that came too late, or a program that ended halfway: the list then differs from
    /// what QEMU has. A device that nobody knows of goes back to this computer.
    Status compare()
    {
        const Result<QJsonValue> reply = m_client.execute(u"qom-list"_s, {{u"path"_s, u"/machine/peripheral"_s}}, QmpTimeoutMs);
        if (!reply) {
            return fail(reply.error());
        }
        QStringList there;
        const QJsonArray entries = reply->toArray();
        for (const auto &entry : entries) {
            if (const QString id = entry.toObject().value("name"_L1).toString(); id.startsWith("usbhost"_L1)) {
                there.append(id);
            }
        }
        state.devices.removeIf([&there](const Attached &attached) {
            return !there.contains(attached.id);
        });
        for (const QString &id : std::as_const(there)) {
            if (!std::ranges::contains(state.devices, id, &Attached::id)) {
                if (const Status removed = remove(id); !removed) {
                    return removed;
                }
            }
        }
        return {};
    }

    Session(FolderLock lock, QString runtimeDir, QmpClient client, VmConfig running, State present)
        : state(std::move(present))
        , m_lock(std::move(lock))
        , m_runtimeDir(std::move(runtimeDir))
        , m_client(std::move(client))
        , m_running(std::move(running))
    {
    }

    FolderLock m_lock;
    QString m_runtimeDir;
    QmpClient m_client;
    VmConfig m_running;
};

/// Calls @p changed when a USB device or a disk comes or goes, or when something is mounted.
class Watcher : public QObject
{
public:
    /// @p changed tells whether it could do its work. If not, it is called again after a while.
    explicit Watcher(std::function<bool()> changed)
        : m_context(udev_new(), udev_unref)
        , m_monitor(m_context ? udev_monitor_new_from_netlink(m_context.get(), "udev") : nullptr, udev_monitor_unref)
        , m_mounts(u"/proc/self/mountinfo"_s)
    {
        m_settle.setSingleShot(true);
        m_settle.setInterval(SettleMs);
        m_again.setSingleShot(true);
        connect(&m_again, &QTimer::timeout, &m_settle, qOverload<>(&QTimer::start));
        connect(&m_settle, &QTimer::timeout, this, [this, changed = std::move(changed)] {
            m_again.stop();
            if (changed()) {
                m_waitMs = FirstWaitMs;
                return;
            }
            // Another program has the VM for itself, such as for a snapshot.
            m_again.start(m_waitMs);
            m_waitMs = std::min(2 * m_waitMs, LastWaitMs);
        });
        const bool follows = m_monitor && udev_monitor_filter_add_match_subsystem_devtype(m_monitor.get(), "usb", "usb_device") == 0
            && udev_monitor_filter_add_match_subsystem_devtype(m_monitor.get(), "block", nullptr) == 0 && udev_monitor_enable_receiving(m_monitor.get()) == 0;
        if (follows) {
            auto *notifier = new QSocketNotifier(udev_monitor_get_fd(m_monitor.get()), QSocketNotifier::Read, this);
            connect(notifier, &QSocketNotifier::activated, this, [this] {
                while (udev_device *device = udev_monitor_receive_device(m_monitor.get())) {
                    udev_device_unref(device);
                }
                m_settle.start();
            });
        }
        if (m_mounts.open(QIODevice::ReadOnly | QIODevice::Unbuffered)) {
            auto *notifier = new QSocketNotifier(m_mounts.handle(), QSocketNotifier::Exception, this);
            connect(notifier, &QSocketNotifier::activated, &m_settle, qOverload<>(&QTimer::start));
        }
        if (!follows || HostUse::thisComputer().root != u"/"_s) {
            // Nobody reports changes, so look now and then.
            auto *poll = new QTimer(this);
            connect(poll, &QTimer::timeout, &m_settle, qOverload<>(&QTimer::start));
            poll->start(2000);
        }
        m_settle.start(0);
        m_settle.setInterval(SettleMs);
    }

private:
    std::unique_ptr<udev, decltype(&udev_unref)> m_context;
    std::unique_ptr<udev_monitor, decltype(&udev_monitor_unref)> m_monitor;
    QFile m_mounts;
    QTimer m_settle;
    QTimer m_again;
    int m_waitMs = FirstWaitMs;
};

} // namespace

QByteArray State::toJson() const
{
    QJsonArray deviceArray;
    for (const Attached &device : devices) {
        deviceArray.append(QJsonObject{
            {u"id"_s, device.id},
            {u"port"_s, device.port},
            {u"node"_s, device.node},
            {u"title"_s, device.title},
            {u"vmPort"_s, device.vmPort},
            {u"choice"_s, device.choice},
        });
    }
    QJsonObject problemObject;
    for (auto problem = problems.cbegin(); problem != problems.cend(); ++problem) {
        problemObject.insert(problem.key(), problem.value());
    }
    return QJsonDocument(QJsonObject{
                             {u"version"_s, StateVersion},
                             {u"vm"_s, vmName},
                             {u"devices"_s, deviceArray},
                             {u"released"_s, QJsonArray::fromStringList(released)},
                             {u"problems"_s, problemObject},
                         })
        .toJson(QJsonDocument::Indented);
}

Result<State> State::fromJson(const QByteArray &data)
{
    const QJsonDocument document = QJsonDocument::fromJson(data);
    QList<ConfigIssue> issues;
    JsonObjectReader root(document.object(), u"$"_s, &issues);
    (void)root.readInteger("version"_L1, StateVersion, StateVersion);
    State state;
    state.vmName = root.readString("vm"_L1).value_or(QString());
    const QJsonArray deviceArray = root.readArray("devices"_L1, Limits::MaxUsbPorts).value_or(QJsonArray());
    for (qsizetype i = 0; i < deviceArray.size(); ++i) {
        JsonObjectReader reader(deviceArray.at(i).toObject(), u"$.devices[%1]"_s.arg(i), &issues);
        Attached device;
        device.id = reader.readString("id"_L1).value_or(QString());
        device.port = reader.readString("port"_L1).value_or(QString());
        device.node = reader.readString("node"_L1).value_or(QString());
        device.title = reader.readString("title"_L1).value_or(QString());
        device.vmPort = static_cast<int>(reader.readInteger("vmPort"_L1, 1, Limits::MaxUsbPorts).value_or(1));
        device.choice = reader.readString("choice"_L1).value_or(QString());
        reader.finish();
        state.devices.append(device);
    }
    const QJsonArray releasedArray = root.readArray("released"_L1, Limits::MaxUsbPorts).value_or(QJsonArray());
    for (const auto &entry : releasedArray) {
        state.released.append(entry.toString());
    }
    const QJsonObject problemObject = root.readObject("problems"_L1).value_or(QJsonObject());
    for (auto problem = problemObject.constBegin(); problem != problemObject.constEnd(); ++problem) {
        state.problems.insert(problem.key(), problem.value().toString());
    }
    root.finish();
    if (!issues.isEmpty()) {
        return fail(ErrorCode::InvalidConfig, i18n("The list of USB devices of a running virtual machine is damaged."), issueTexts(issues));
    }
    return state;
}

Result<State> State::load(const QString &runtimeDir)
{
    const QString path = statePath(runtimeDir);
    if (!QFileInfo::exists(path)) {
        return State{};
    }
    const Result<QByteArray> data = readFileLimited(path, MaxStateBytes);
    return data ? fromJson(*data) : fail(data.error());
}

Changes changes(const QList<UsbDeviceConfig> &wanted, const QList<UsbDevices::Device> &present, const State &state)
{
    Changes result;
    QStringList served;
    QStringList taken;
    QStringList linked;
    for (const Attached &attached : state.devices) {
        const auto device = std::ranges::find(present, attached.node, &UsbDevices::Device::node);
        const bool here = device != present.end() && device->port == attached.port;
        const auto choice = std::ranges::find(wanted, attached.choice, &UsbDeviceConfig::id);
        const bool stillChosen = attached.choice.isEmpty() || (here && choice != wanted.end() && UsbDevices::matches(*choice, *device));
        if (!here || !stillChosen) {
            result.remove.append(attached.id);
            continue;
        }
        taken.append(attached.node);
        served.append(attached.choice);
    }
    for (const UsbDeviceConfig &choice : wanted) {
        if (served.contains(choice.id)) {
            continue;
        }
        // The user connected it by hand before it came into the settings.
        const auto byHand = std::ranges::find_if(state.devices, [&](const Attached &attached) {
            const auto device = std::ranges::find(present, attached.node, &UsbDevices::Device::node);
            return attached.choice.isEmpty() && !linked.contains(attached.id) && device != present.end() && device->port == attached.port
                && UsbDevices::matches(choice, *device);
        });
        if (byHand != state.devices.end()) {
            linked.append(byHand->id);
            result.link.append({byHand->id, choice.id});
            continue;
        }
        const auto matching = std::ranges::find_if(present, [&](const UsbDevices::Device &device) {
            return UsbDevices::matches(choice, device) && !taken.contains(device.node);
        });
        if (matching == present.end()) {
            continue;
        }
        if (state.released.contains(choice.id)) {
            result.released.append(choice.id);
            continue;
        }
        taken.append(matching->node);
        result.add.append({*matching, choice.id});
    }
    return result;
}

int freePort(const VmConfig &running, const State &state)
{
    for (int port = Hardware::usbPorts(running.input); port >= (running.input.tablet ? 2 : 1); --port) {
        const bool isStick = std::ranges::any_of(running.disks, [port](const DiskConfig &disk) {
            return disk.bus == DiskBus::Usb && disk.unit == port;
        });
        if (!isStick && !std::ranges::contains(state.devices, port, &Attached::vmPort)) {
            return port;
        }
    }
    return 0;
}

QString holder(const UsbDevices::Device &device)
{
    const QString other = holderOf(device, {});
    return other.isEmpty() ? diskHolder(device) : other;
}

Status attach(const VmConfig &config, const UsbDevices::Device &device)
{
    {
        Result<Session> session = Session::open(config.uuid);
        if (!session) {
            return fail(session.error());
        }
        (void)session->dropGone(UsbDevices::read(HostUse::thisComputer()));
        if (std::ranges::contains(session->state.devices, device.node, &Attached::node)) {
            return session->save();
        }
        // When it is one of the settings that was taken back before, it is that one again.
        QString choice;
        for (const UsbDeviceConfig &wanted : config.usbDevices) {
            if (UsbDevices::matches(wanted, device) && !std::ranges::contains(session->state.devices, wanted.id, &Attached::choice)) {
                choice = wanted.id;
                break;
            }
        }
        if (const Status added = session->add(device, choice); !added) {
            (void)session->save();
            return added;
        }
        session->state.released.removeAll(choice);
        session->state.problems.remove(choice);
        if (const Status saved = session->save(); !saved) {
            return saved;
        }
    }
    // The device can be pulled out, and then the VM has to lose it too. Without the watcher that happens
    // at the next change by hand.
    (void)startWatcher(config);
    return {};
}

Status release(const VmConfig &config, const QString &port)
{
    Result<Session> session = Session::open(config.uuid);
    if (!session) {
        return fail(session.error());
    }
    const QStringList gone = session->dropGone(UsbDevices::read(HostUse::thisComputer()));
    const auto found = std::ranges::find(session->state.devices, port, &Attached::port);
    if (found == session->state.devices.end()) {
        const Status saved = session->save();
        return gone.contains(port) ? saved : fail(ErrorCode::NotFound, i18n("The virtual machine does not have the USB device in port %1.", port));
    }
    const QString id = found->id;
    const QString choice = found->choice;
    if (const Status removed = session->remove(id); !removed) {
        return removed;
    }
    if (!choice.isEmpty()) {
        session->state.released.append(choice);
    }
    return session->save();
}

Status follow(const QUuid &uuid, const QString &vmFolder)
{
    const Result<QString> runtimeDir = Paths::runtimeDir(uuid);
    if (!runtimeDir || !QFileInfo::exists(CommandLine::controlMonitorSocket(*runtimeDir))) {
        return {};
    }
    struct Look {
        QList<UsbDeviceConfig> wanted;
        QList<UsbDevices::Device> present;
    };
    const auto look = [&vmFolder]() -> Result<Look> {
        const Result<VmConfig> config = VmStore::load(vmFolder);
        if (!config) {
            return fail(config.error());
        }
        if (!config->usbDevices.isEmpty() && !LocalAccess::open(vmFolder, *config).isEmpty()) {
            return fail(ErrorCode::WrongState, i18n("The settings name things of this computer that nobody agreed to here."));
        }
        return Look{config->usbDevices, UsbDevices::read(HostUse::thisComputer())};
    };
    // Without a lock first: mostly there is nothing to do.
    const Result<Look> early = look();
    if (!early) {
        return fail(early.error());
    }
    const Result<State> before = State::load(*runtimeDir);
    if (!before) {
        return fail(before.error());
    }
    const Changes first = changes(early->wanted, early->present, *before);
    if (first.remove.isEmpty() && first.add.isEmpty() && first.link.isEmpty() && first.released == before->released && before->problems.isEmpty()) {
        return {};
    }
    Result<Session> session = Session::open(uuid);
    if (!session) {
        return fail(session.error());
    }
    // Much can have happened while this waited for its turn.
    const Result<Look> late = look();
    if (!late) {
        return fail(late.error());
    }
    const Changes now = changes(late->wanted, late->present, session->state);
    for (const QString &id : now.remove) {
        (void)session->remove(id);
    }
    for (const auto &[id, choice] : now.link) {
        std::ranges::find(session->state.devices, id, &Attached::id)->choice = choice;
    }
    session->state.released = now.released;
    session->state.problems.clear();
    for (const auto &[device, choice] : now.add) {
        if (const Status added = session->add(device, choice); !added) {
            session->state.problems.insert(choice, added.error().fullText());
        }
        // After each one, so that an interruption leaves a true list.
        if (const Status saved = session->save(); !saved) {
            return saved;
        }
    }
    return session->save();
}

Status startWatcher(const VmConfig &config)
{
    const QString name = Paths::cardUnitName(config.uuid, u"usb"_s);
    const Result<QString> runtimeDir = Paths::runtimeDir(config.uuid);
    const bool needed = !config.usbDevices.isEmpty() || (runtimeDir && !State::load(*runtimeDir).value_or(State{}).devices.isEmpty());
    if (!needed || Systemd::state(name).value_or(UnitState::Absent) == UnitState::Active) {
        return {};
    }
    UnitSpec unit;
    unit.name = name;
    unit.description = i18n("USB devices of %1", config.name);
    unit.execStart = {Paths::cliBinary(), u"internal"_s, u"usb-watch"_s, Paths::uuidText(config.uuid)};
    unit.environment = HostUse::unitEnvironment();
    unit.partOf = Paths::unitName(config.uuid);
    unit.slice = u"app-plasmavm.slice"_s;
    unit.timeoutStopSec = 10;
    return Systemd::startTransient(unit, LockTimeoutMs);
}

int watch(const QUuid &uuid)
{
    const Result<QString> runtimeDir = Paths::runtimeDir(uuid);
    const Result<LaunchPlan> plan = runtimeDir ? LaunchPlan::load(*runtimeDir) : fail(runtimeDir.error());
    if (!plan) {
        (void)std::fputs(qPrintable(plan.error().fullText() + u'\n'), stderr);
        return 1;
    }
    QString last;
    const Watcher watcher([&] {
        const Status done = follow(uuid, plan->vmFolder);
        const State state = State::load(*runtimeDir).value_or(State{});
        QStringList problems = state.problems.values();
        if (!done) {
            problems.append(done.error().fullText());
        }
        problems.sort();
        if (const QString text = problems.join(u'\n'); text != last) {
            last = text;
            (void)std::fputs(qPrintable(text + u'\n'), stderr);
        }
        return done.has_value();
    });
    return QCoreApplication::exec();
}

} // namespace PlasmaVm::UsbControl
