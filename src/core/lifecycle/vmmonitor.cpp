// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/vmmonitor.h"

#include "config/vmstore.h"
#include "qemu/commandline.h"
#include "qmp/qmpsession.h"
#include "util/background.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDateTime>
#include <QFileInfo>
#include <QJsonObject>
#include <QLocale>
#include <QSet>

#include <algorithm>
#include <array>
#include <memory>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr QLatin1StringView Service("org.freedesktop.systemd1");
constexpr QLatin1StringView ManagerPath("/org/freedesktop/systemd1");
constexpr QLatin1StringView ManagerInterface("org.freedesktop.systemd1.Manager");
/// Changes come in bursts: a start alone gives a handful of signals.
constexpr int CombineMs = 60;
/// How often a machine that is starting is looked at.
constexpr int StartingMs = 500;

/// The part of a unit's object path that its name turns into: everything but letters and
/// digits is written as _ and two hex digits.
QString escapedForPath(const QString &unitName)
{
    QString result;
    const QByteArray bytes = unitName.toUtf8();
    for (const char byte : bytes) {
        const bool plain = (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9' && !result.isEmpty());
        result += plain ? QString(QLatin1Char(byte)) : u"_%1"_s.arg(static_cast<uint>(static_cast<unsigned char>(byte)), 2, 16, QLatin1Char('0'));
    }
    return result;
}

} // namespace

VmMonitor::VmMonitor(Loader loader, QObject *parent)
    : QObject(parent)
    , m_loader(std::move(loader))
{
    m_timer.setSingleShot(true);
    m_timer.setInterval(CombineMs);
    connect(&m_timer, &QTimer::timeout, this, &VmMonitor::load);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, &VmMonitor::refresh);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, &VmMonitor::refresh);
}

VmMonitor::~VmMonitor()
{
    // The loader belongs to this object.
    if (m_thread) {
        m_thread->wait();
    }
}

void VmMonitor::start()
{
    QDBusConnection bus = QDBusConnection::sessionBus();
    // Without a subscriber systemd sends no signals.
    bus.asyncCall(QDBusMessage::createMethodCall(QString(Service), QString(ManagerPath), QString(ManagerInterface), u"Subscribe"_s));
    for (const QString &name : {u"UnitNew"_s, u"UnitRemoved"_s}) {
        bus.connect(QString(Service), QString(ManagerPath), QString(ManagerInterface), name, this, SLOT(onUnitSignal(QDBusMessage)));
    }
    bus.connect(QString(Service), QString(), u"org.freedesktop.DBus.Properties"_s, u"PropertiesChanged"_s, this, SLOT(onUnitSignal(QDBusMessage)));
    load();
}

void VmMonitor::onUnitSignal(const QDBusMessage &message)
{
    // Only units of virtual machines matter; the user manager has many others.
    static const QString pathPrefix = QString(ManagerPath) + u"/unit/"_s + escapedForPath(Paths::unitPrefix());
    const bool concernsVm = message.member() == "PropertiesChanged"_L1 ? message.path().startsWith(pathPrefix)
                                                                       : message.arguments().value(0).toString().startsWith(Paths::unitPrefix());
    if (concernsVm) {
        refresh();
    }
}

void VmMonitor::refresh()
{
    if (!m_timer.isActive()) {
        m_timer.start();
    }
}

void VmMonitor::load()
{
    if (m_loading) {
        m_again = true;
        return;
    }
    m_loading = true;
    auto snapshot = std::make_shared<VmSnapshot>();
    m_thread = startThread(
        this,
        [this, snapshot] {
            *snapshot = m_loader();
        },
        [this, snapshot] {
            apply(std::move(*snapshot));
        });
}

void VmMonitor::apply(VmSnapshot snapshot)
{
    m_loading = false;
    m_snapshot = std::move(snapshot);
    for (VmEntry &entry : m_snapshot.entries) {
        if (entry.status && entry.vm.config && m_watchdogs.contains(entry.vm.config->uuid)) {
            entry.status->warnings.append(m_watchdogs.value(entry.vm.config->uuid));
        }
    }
    m_loaded = true;
    if (std::exchange(m_again, false)) {
        refresh();
    }
    // systemd calls the unit active a moment before QEMU opens its control socket, and nothing
    // reports that moment. So a machine that is starting is looked at again.
    const bool starting = std::ranges::any_of(m_snapshot.entries, [](const VmEntry &entry) {
        return entry.state() == VmState::Starting;
    });
    if (starting) {
        QTimer::singleShot(StartingMs, this, &VmMonitor::refresh);
    }
    updateWatches();
    updateSessions();
    Q_EMIT changed();
}

const VmEntry *VmMonitor::find(const QString &folder) const
{
    const auto found = std::ranges::find_if(m_snapshot.entries, [&folder](const VmEntry &entry) {
        return entry.vm.folder == folder;
    });
    return found == m_snapshot.entries.cend() ? nullptr : &*found;
}

QmpSession *VmMonitor::session(const QUuid &uuid) const
{
    return m_sessions.value(uuid);
}

QString VmMonitor::watchdogText(const QString &action)
{
    const QString time = QLocale().toString(QDateTime::currentDateTime(), QLocale::ShortFormat);
    if (action == "reset"_L1) {
        return i18n("%1: the guest did not answer its watchdog any more and was reset.", time);
    }
    if (action == "poweroff"_L1 || action == "shutdown"_L1) {
        return i18n("%1: the guest did not answer its watchdog any more and was turned off.", time);
    }
    if (action == "pause"_L1) {
        return i18n("%1: the guest did not answer its watchdog any more and was paused.", time);
    }
    return i18n("%1: the guest did not answer its watchdog any more.", time);
}

void VmMonitor::updateSessions()
{
    QSet<QUuid> running;
    for (const VmEntry &entry : std::as_const(m_snapshot.entries)) {
        if (entry.vm.usable() && (entry.state() == VmState::Running || entry.state() == VmState::Paused || entry.state() == VmState::Stopping)) {
            running.insert(entry.vm.validConfig().uuid);
        }
    }
    const QList<QUuid> present = m_sessions.keys();
    for (const QUuid &uuid : present) {
        if (!running.contains(uuid)) {
            Q_EMIT sessionClosing(uuid);
            QmpSession *session = m_sessions.take(uuid);
            session->stop();
            session->deleteLater();
        }
    }
    for (const QUuid &uuid : std::as_const(running)) {
        const Result<QString> runtimeDir = Paths::runtimeDir(uuid);
        if (m_sessions.contains(uuid) || !runtimeDir) {
            continue;
        }
        auto *session = new QmpSession(CommandLine::sessionMonitorSocket(*runtimeDir), this);
        m_sessions.insert(uuid, session);
        m_watchdogs.remove(uuid);
        connect(session, &QmpSession::eventReceived, this, [this, uuid](const QString &name, const QJsonObject &data) {
            static constexpr std::array Interesting{"STOP"_L1,
                                                    "RESUME"_L1,
                                                    "SHUTDOWN"_L1,
                                                    "POWERDOWN"_L1,
                                                    "RESET"_L1,
                                                    "GUEST_PANICKED"_L1,
                                                    "BLOCK_IO_ERROR"_L1,
                                                    "DEVICE_TRAY_MOVED"_L1};
            if (name == "WATCHDOG"_L1) {
                m_watchdogs.insert(uuid, watchdogText(data.value("action"_L1).toString()));
                refresh();
                Q_EMIT guestCrashed(uuid);
            } else if (std::ranges::contains(Interesting, name)) {
                refresh();
                if (name == "GUEST_PANICKED"_L1) {
                    Q_EMIT guestCrashed(uuid);
                }
            }
        });
        // The state may have changed before the connection could report it.
        connect(session, &QmpSession::ready, this, &VmMonitor::refresh);
        session->start();
    }
}

void VmMonitor::updateWatches()
{
    // A file that is replaced, which is how configurations are saved, is no longer watched
    // afterwards, so what is watched is compared with what should be every time.
    QStringList present = m_watcher.files() + m_watcher.directories();
    const QStringList &wanted = m_snapshot.watchPaths;
    QStringList stale;
    std::ranges::copy_if(present, std::back_inserter(stale), [&wanted](const QString &path) {
        return !wanted.contains(path);
    });
    if (!stale.isEmpty()) {
        m_watcher.removePaths(stale);
    }
    QStringList missing;
    std::ranges::copy_if(wanted, std::back_inserter(missing), [&present](const QString &path) {
        return !present.contains(path) && QFileInfo::exists(path);
    });
    if (!missing.isEmpty()) {
        m_watcher.addPaths(missing);
    }
}

VmSnapshot VmMonitor::readAll()
{
    VmSnapshot snapshot;
    const QString registryFile = Registry::defaultFilePath();
    // The folder too: the registry file may not exist yet, and saving replaces it.
    snapshot.watchPaths = {QFileInfo(registryFile).absolutePath(), registryFile};
    Result<Inventory> inventory = Inventory::load();
    if (!inventory) {
        snapshot.registryError = inventory.error();
        return snapshot;
    }
    snapshot.problems = inventory->discovery.problems;
    if (Result<Groups> groups = Groups::load()) {
        snapshot.groups = std::move(*groups);
        snapshot.watchPaths.append(Groups::filePath());
    }
    const QStringList locations = inventory->registry.locations();
    snapshot.watchPaths += locations;
    for (const QString &location : locations) {
        // To notice that a missing location appears.
        if (!QFileInfo::exists(location)) {
            snapshot.watchPaths.append(QFileInfo(location).absolutePath());
        }
    }
    for (KnownVm &vm : inventory->discovery.vms) {
        snapshot.watchPaths += {vm.folder, VmStore::configPath(vm.folder)};
        VmEntry entry;
        if (vm.usable()) {
            if (Result<VmStatus> status = VmControl::status(vm)) {
                entry.status = std::move(*status);
            } else {
                entry.statusError = status.error();
            }
        }
        entry.vm = std::move(vm);
        snapshot.entries.append(std::move(entry));
    }
    std::ranges::sort(snapshot.entries, [](const VmEntry &a, const VmEntry &b) {
        const auto name = [](const VmEntry &entry) {
            return entry.vm.config ? entry.vm.config->name : QFileInfo(entry.vm.folder).fileName();
        };
        const int order = QString::localeAwareCompare(name(a), name(b));
        return order != 0 ? order < 0 : a.vm.folder < b.vm.folder;
    });
    snapshot.watchPaths.removeDuplicates();
    return snapshot;
}

} // namespace PlasmaVm
