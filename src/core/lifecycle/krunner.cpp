// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/krunner.h"

#include "lifecycle/systemd.h"
#include "lifecycle/vmcontrol.h"
#include "manage/inventory.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusError>
#include <QDBusMetaType>
#include <QUuid>

#include <algorithm>
#include <chrono>
#include <cstdio>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr QLatin1StringView StartAction("start");
constexpr std::chrono::seconds IdleTime{60};
constexpr int StartTimeoutMs = 10000;

// The order of a line among those of others, as KRunner counts it.
constexpr int WholeName = 100;
constexpr int BeginOfName = 50;
constexpr int PartOfName = 30;

void logLine(const QString &text)
{
    (void)std::fputs(qPrintable(text + u'\n'), stderr);
}

int categoryOf(const QString &name, const QString &wanted)
{
    if (name.compare(wanted, Qt::CaseInsensitive) == 0) {
        return WholeName;
    }
    if (name.startsWith(wanted, Qt::CaseInsensitive)) {
        return BeginOfName;
    }
    return name.contains(wanted, Qt::CaseInsensitive) ? PartOfName : 0;
}

/// In a unit of its own: what this service starts by itself would end together with it.
Status openApplication(const QStringList &arguments, const QString &token)
{
    UnitSpec spec;
    spec.name = u"app-io.github.nvaert1986.plasmavirtualmachines@"_s + QUuid::createUuid().toString(QUuid::Id128) + u".service"_s;
    spec.description = i18n("Plasma Virtual Machines");
    spec.execStart = QStringList{Paths::applicationBinary()} + arguments;
    spec.slice = u"app.slice"_s;
    spec.fileMask = 022;
    if (!token.isEmpty()) {
        spec.environment = {u"XDG_ACTIVATION_TOKEN="_s + token};
    }
    return Systemd::startTransient(spec, StartTimeoutMs);
}

} // namespace

QDBusArgument &operator<<(QDBusArgument &argument, const RunnerAction &action)
{
    argument.beginStructure();
    argument << action.id << action.text << action.icon;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, RunnerAction &action)
{
    argument.beginStructure();
    argument >> action.id >> action.text >> action.icon;
    argument.endStructure();
    return argument; // NOLINT(bugprone-return-const-ref-from-parameter): the form that Qt asks for
}

QDBusArgument &operator<<(QDBusArgument &argument, const RunnerMatch &match)
{
    argument.beginStructure();
    argument << match.id << match.text << match.icon << match.category << match.relevance << match.properties;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, RunnerMatch &match)
{
    argument.beginStructure();
    argument >> match.id >> match.text >> match.icon >> match.category >> match.relevance >> match.properties;
    argument.endStructure();
    return argument; // NOLINT(bugprone-return-const-ref-from-parameter)
}

Runner::Runner(Open open, QObject *parent)
    : QObject(parent)
    , m_open(std::move(open))
{
    qDBusRegisterMetaType<RunnerAction>();
    qDBusRegisterMetaType<RunnerActions>();
    qDBusRegisterMetaType<RunnerMatch>();
    qDBusRegisterMetaType<RunnerMatches>();
    m_idle.setSingleShot(true);
    m_idle.setInterval(IdleTime);
    connect(&m_idle, &QTimer::timeout, this, &Runner::idle);
    m_idle.start();
}

int Runner::serve()
{
    Runner runner(openApplication);
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.registerObject(u"/runner"_s, &runner, QDBusConnection::ExportAllSlots) || !bus.registerService(ServiceName)) {
        logLine(i18n("KRunner cannot be answered: %1", bus.lastError().message()));
        return 1;
    }
    connect(&runner, &Runner::idle, qApp, &QCoreApplication::quit);
    return QCoreApplication::exec();
}

RunnerActions Runner::Actions()
{
    m_idle.start();
    return {{QString(StartAction), i18nc("@action", "Start"), u"media-playback-start"_s}};
}

RunnerMatches Runner::Match(const QString &query)
{
    m_idle.start();
    const QString wanted = query.trimmed();
    if (wanted.isEmpty() || wanted.size() > MaxQuery) {
        return {};
    }
    const Result<Inventory> inventory = Inventory::load();
    if (!inventory) {
        logLine(inventory.error().fullText());
        return {};
    }

    struct Found {
        const VmConfig *config;
        int category;
    };
    QList<Found> found;
    for (const KnownVm &vm : inventory->discovery.vms) {
        if (!vm.usable()) {
            continue;
        }
        if (const int category = categoryOf(vm.validConfig().name, wanted); category > 0) {
            found.append({&vm.validConfig(), category});
        }
    }
    std::ranges::stable_sort(found, std::greater(), &Found::category);
    found.resize(std::min<qsizetype>(found.size(), MaxMatches));

    RunnerMatches matches;
    for (const auto &[config, category] : std::as_const(found)) {
        // Only for those that are shown: each of them is a question to systemd.
        const bool isOff = !config->isTemplate && VmControl::state(*config).value_or(VmState::Running) == VmState::Stopped;
        matches.append(RunnerMatch{
            .id = config->uuid.toString(QUuid::WithoutBraces),
            .text = config->name,
            .icon = u"io.github.nvaert1986.plasmavirtualmachines"_s,
            .category = category,
            .relevance = category / 100.0,
            .properties = {{u"subtext"_s, config->isTemplate ? i18n("Template of a virtual machine") : i18n("Virtual machine")},
                           {u"actions"_s, isOff ? QStringList{QString(StartAction)} : QStringList()}},
        });
    }
    return matches;
}

void Runner::SetActivationToken(const QString &token)
{
    m_token = token;
}

void Runner::Run(const QString &id, const QString &action)
{
    m_idle.start();
    const QString token = std::exchange(m_token, {});
    const QUuid vm = QUuid::fromString(id);
    if (vm.isNull() || (!action.isEmpty() && action != StartAction)) {
        return;
    }
    // The application starts it, as that can ask for a password or an agreement.
    const QString option = action.isEmpty() ? u"--show"_s : u"--start"_s;
    if (const Status opened = m_open({option, u"--vm"_s, vm.toString(QUuid::WithoutBraces)}, token); !opened) {
        logLine(opened.error().fullText());
    }
}

void Runner::Teardown()
{
}

} // namespace PlasmaVm
