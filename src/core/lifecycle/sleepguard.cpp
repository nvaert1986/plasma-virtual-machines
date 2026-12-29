// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/sleepguard.h"

#include "host/hostuse.h"
#include "lifecycle/guestcontrol.h"
#include "lifecycle/vmcontrol.h"
#include "manage/inventory.h"
#include "manage/vmmanager.h"
#include "qemu/commandline.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusUnixFileDescriptor>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <cstdio>

using namespace Qt::Literals::StringLiterals;

namespace PlasmaVm::SleepGuard
{

namespace
{

constexpr QLatin1StringView Service("org.freedesktop.login1");
constexpr QLatin1StringView Path("/org/freedesktop/login1");
constexpr QLatin1StringView Interface("org.freedesktop.login1.Manager");
constexpr int CallTimeoutMs = 5000;

QDBusConnection bus()
{
    const QString address = qEnvironmentVariable("PLASMA_VM_LOGIND_BUS");
    return address.isEmpty() ? QDBusConnection::systemBus() : QDBusConnection::connectToBus(address, u"plasma-vm-logind"_s);
}

void logLine(const QString &text)
{
    (void)std::fputs(qPrintable(text + u'\n'), stderr);
}

/// In the runtime directory of a VM that was paused here. It is there for a service that was started again
/// while the computer slept.
QString asleepFile(const QString &runtimeDir)
{
    return QDir(runtimeDir).filePath(u"asleep"_s);
}

QString offFile()
{
    return QDir(Paths::configDir()).filePath(u"run-on-at-sleep"_s);
}

QList<KnownVm> runningVms()
{
    const Result<Inventory> inventory = Inventory::load();
    if (!inventory) {
        logLine(inventory.error().fullText());
        return {};
    }
    QList<KnownVm> running;
    for (const KnownVm &vm : inventory->discovery.vms) {
        if (vm.config && VmManager::isRunningFromFolder(vm)) {
            running.append(vm);
        }
    }
    return running;
}

/// Waits for the signal of logind. As long as it holds the lock, logind waits before the computer sleeps, at
/// most for the time that is set there, which is five seconds (SLP-3).
class Watcher : public QObject
{
    Q_OBJECT

public:
    explicit Watcher(QDBusConnection connection)
        : m_bus(std::move(connection))
    {
    }

    bool start()
    {
        if (!m_bus.connect(Service, Path, Interface, u"PrepareForSleep"_s, this, SLOT(prepare(bool)))) {
            return false;
        }
        hold();
        // One that was started again after the computer slept.
        resumeAll();
        return m_lock.isValid();
    }

public Q_SLOTS:
    void prepare(bool sleeping)
    {
        if (sleeping) {
            pauseAll();
            m_lock = {};
        } else {
            hold();
            resumeAll();
        }
    }

private:
    void hold()
    {
        QDBusMessage call = QDBusMessage::createMethodCall(Service, Path, Interface, u"Inhibit"_s);
        call << u"sleep"_s << i18n("Plasma Virtual Machines") << i18n("Virtual machines are paused first") << u"delay"_s;
        const QDBusReply<QDBusUnixFileDescriptor> reply = m_bus.call(call, QDBus::Block, CallTimeoutMs);
        if (reply.isValid()) {
            m_lock = reply.value();
        } else {
            logLine(i18n("Virtual machines cannot be paused in time before this computer sleeps: %1", reply.error().message()));
        }
    }

    QDBusConnection m_bus;
    QDBusUnixFileDescriptor m_lock;
};

} // namespace

UnitSpec unit()
{
    UnitSpec spec;
    spec.name = Paths::sleepUnitName();
    spec.description = i18n("Pauses virtual machines while this computer sleeps");
    spec.execStart = {Paths::cliBinary(), u"internal"_s, u"sleep-watch"_s};
    spec.environment = HostUse::unitEnvironment();
    if (qEnvironmentVariableIsSet("PLASMA_VM_UNIT_PREFIX")) {
        // It has to find the units of the VMs.
        spec.environment.append(u"PLASMA_VM_UNIT_PREFIX="_s + qEnvironmentVariable("PLASMA_VM_UNIT_PREFIX"));
    }
    spec.slice = u"app-plasmavm.slice"_s;
    spec.timeoutStopSec = 10;
    spec.shared = true;
    return spec;
}

int watch()
{
    Watcher watcher(bus());
    if (!watcher.start()) {
        // Without logind there is nothing to wait for. A failure would only be tried again and again.
        logLine(i18n("The login manager of systemd does not answer. Virtual machines are not paused when this computer sleeps."));
        return 0;
    }
    return QCoreApplication::exec();
}

void pauseAll()
{
    if (!isOn()) {
        return;
    }
    const QList<KnownVm> vms = runningVms();
    for (const KnownVm &vm : vms) {
        const VmConfig &config = vm.validConfig();
        const Result<QString> runtimeDir = Paths::runtimeDir(config.uuid);
        // One that the user paused stays that way after the sleep.
        if (!config.lifecycle.pauseAtSleep || !runtimeDir || VmControl::state(config).value_or(VmState::Stopped) != VmState::Running) {
            continue;
        }
        // First the note: a VM that is paused without one would stand still for ever.
        Status done = writeFileAtomic(asleepFile(*runtimeDir), {});
        if (done) {
            done = VmControl::pause(vm);
            if (!done) {
                QFile::remove(asleepFile(*runtimeDir));
            }
        }
        if (!done) {
            logLine(config.name + u": "_s + done.error().fullText());
        }
    }
}

void resumeAll()
{
    const QList<KnownVm> vms = runningVms();
    for (const KnownVm &vm : vms) {
        const VmConfig &config = vm.validConfig();
        const Result<QString> runtimeDir = Paths::runtimeDir(config.uuid);
        if (!runtimeDir || !QFileInfo::exists(asleepFile(*runtimeDir))) {
            continue;
        }
        if (VmControl::state(config).value_or(VmState::Paused) != VmState::Paused) {
            // The user was first.
            QFile::remove(asleepFile(*runtimeDir));
            continue;
        }
        if (const Status resumed = VmControl::resume(vm); !resumed) {
            logLine(config.name + u": "_s + resumed.error().fullText());
            continue;
        }
        QFile::remove(asleepFile(*runtimeDir));
        if (config.agents.qemu) {
            if (Result<QemuGuestAgent> agent = QemuGuestAgent::connectTo(CommandLine::guestAgentSocket(*runtimeDir))) {
                const qint64 now = QDateTime::currentMSecsSinceEpoch() * 1000000;
                (void)agent->execute(u"guest-set-time"_s, {{u"time"_s, now}}, 10000);
            }
        }
    }
}

bool isOn()
{
    return !QFileInfo::exists(offFile());
}

Status setOn(bool on)
{
    if (!on) {
        if (!QDir().mkpath(Paths::configDir())) {
            return fail(ErrorCode::Io, i18n("Cannot create the folder %1.", Paths::configDir()));
        }
        return writeFileAtomic(offFile(), {});
    }
    if (QFileInfo::exists(offFile()) && !QFile::remove(offFile())) {
        return fail(ErrorCode::Io, i18n("Cannot remove %1.", offFile()));
    }
    return {};
}

} // namespace PlasmaVm::SleepGuard

#include "sleepguard.moc"
