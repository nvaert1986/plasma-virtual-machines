// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common.h"

#include "lifecycle/launchplan.h"
#include "lifecycle/systemd.h"
#include "registry/localaccess.h"
#include "util/paths.h"

#include "config/vmstore.h"
#include "lifecycle/hotplug.h"

#include <KLocalizedString>

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>

#include <algorithm>
#include <array>
#include <cstdio>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Cli
{

bool Parsed::isSet(const QString &name) const
{
    return m_options.contains(name);
}

QString Parsed::value(const QString &name) const
{
    const QStringList found = m_options.value(name);
    return found.isEmpty() ? QString() : found.constLast();
}

QStringList Parsed::values(const QString &name) const
{
    return m_options.value(name);
}

bool Parsed::json() const
{
    return isSet(u"json"_s);
}

void Parsed::set(const QString &name, const QStringList &values)
{
    m_options.insert(name, values);
}

const QList<CommandSpec> &allCommands()
{
    static const QList<CommandSpec> commands = vmCommands() + templateCommands() + unattendedCommands() + fileCommands() + deviceCommands() + computerCommands() + cardCommands()
        + snapshotCommands() + imageCommands() + lifecycleCommands() + miscCommands();
    return commands;
}

OptionSpec jsonOption()
{
    return OptionSpec{u"json"_s, {}, i18n("Print the result as JSON.")};
}

OptionSpec yesOption()
{
    return OptionSpec{u"yes"_s, {}, i18n("Do not ask for confirmation.")};
}

QTextStream &out()
{
    static QTextStream stream(stdout);
    return stream;
}

QTextStream &err()
{
    static QTextStream stream(stderr);
    return stream;
}

int exitCodeFor(ErrorCode code)
{
    switch (code) {
    case ErrorCode::Usage:
        return Exit::Usage;
    case ErrorCode::NotFound:
        return Exit::NotFound;
    case ErrorCode::WrongState:
    case ErrorCode::Busy:
    case ErrorCode::FilesOpen:
        return Exit::WrongState;
    case ErrorCode::Preflight:
    case ErrorCode::Password:
        return Exit::Preflight;
    case ErrorCode::InvalidConfig:
    case ErrorCode::ConfigTooNew:
        return Exit::InvalidConfig;
    case ErrorCode::Timeout:
        return Exit::Timeout;
    case ErrorCode::Failure:
    case ErrorCode::Io:
    case ErrorCode::Protocol:
    case ErrorCode::Cancelled:
        return Exit::Failure;
    }
    return Exit::Failure;
}

int reportError(const Error &error)
{
    out().flush();
    err() << u"plasma-vm: "_s << error.fullText() << u"\n"_s;
    err().flush();
    return exitCodeFor(error.code);
}

void printJson(const QJsonObject &object)
{
    out() << QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Indented));
    out().flush();
}

void printTable(const QList<QStringList> &rows)
{
    QList<qsizetype> widths;
    for (const QStringList &row : rows) {
        for (qsizetype column = 0; column < row.size(); ++column) {
            if (widths.size() <= column) {
                widths.append(0);
            }
            widths[column] = std::max(widths.at(column), row.at(column).size());
        }
    }
    for (const QStringList &row : rows) {
        QString line;
        for (qsizetype column = 0; column < row.size(); ++column) {
            const bool last = column == row.size() - 1;
            line += last ? row.at(column) : row.at(column).leftJustified(widths.at(column) + 2);
        }
        out() << line << u"\n"_s;
    }
    out().flush();
}

namespace
{

Result<int> parseVlanNumber(const Parsed &parsed, const QString &option)
{
    bool ok = false;
    const int vlan = parsed.value(option).toInt(&ok);
    if (!ok || vlan < 1 || vlan > Limits::MaxVlan) {
        return fail(ErrorCode::Usage, i18n("--%1 must be a number from 1 to %2.", option, Limits::MaxVlan));
    }
    return vlan;
}

/// "router:net1": the network card net1 of the virtual machine "router".
Result<MirrorSource> parseMirrorCard(const QString &text)
{
    const qsizetype colon = text.lastIndexOf(u':');
    if (colon < 1) {
        return fail(ErrorCode::Usage, i18n("--mirror needs a virtual machine and its network card, such as router:net0."));
    }
    const Result<Target> source = loadTarget(text.first(colon));
    if (!source) {
        return fail(source.error());
    }
    const QString nic = text.sliced(colon + 1);
    const auto found = std::ranges::find(source->config.nics, nic, &NicConfig::id);
    if (found == source->config.nics.end() || found->backend != NicBackend::Internal) {
        return fail(ErrorCode::NotFound, i18n("%1 has no network card \"%2\" in an internal network. See: plasma-vm nic list %1", source->config.name, nic));
    }
    return MirrorSource{0, source->config.uuid, nic};
}

Result<NetworkPort> parsePort(const Parsed &parsed)
{
    NetworkPort port;
    const QStringList uses{u"vlan"_s, u"trunk"_s, u"mirror"_s, u"mirror-vlan"_s};
    if (std::ranges::count_if(uses,
                              [&parsed](const QString &use) {
                                  return parsed.isSet(use);
                              })
        > 1) {
        return fail(ErrorCode::Usage, i18n("Give only one of --vlan, --trunk, --mirror and --mirror-vlan."));
    }
    if (parsed.isSet(u"untagged"_s) && !parsed.isSet(u"trunk"_s)) {
        return fail(ErrorCode::Usage, i18n("--untagged belongs to --trunk."));
    }
    const auto readVlan = [&parsed](const QString &option, int *vlan) -> Status {
        const Result<int> number = parseVlanNumber(parsed, option);
        if (!number) {
            return fail(number.error());
        }
        *vlan = *number;
        return {};
    };
    Status read;
    if (parsed.isSet(u"vlan"_s)) {
        port.use = PortUse::Vlan;
        read = readVlan(u"vlan"_s, &port.vlan);
    } else if (parsed.isSet(u"trunk"_s)) {
        port.use = PortUse::Trunk;
        port.trunk = normalizedVlans(parsed.value(u"trunk"_s));
        if (port.trunk.isEmpty()) {
            return fail(ErrorCode::Usage, i18n("--trunk must be a list of VLANs, such as 10,20-30."));
        }
        if (parsed.isSet(u"untagged"_s)) {
            read = readVlan(u"untagged"_s, &port.vlan);
        }
    } else if (parsed.isSet(u"mirror-vlan"_s)) {
        port.use = PortUse::Mirror;
        read = readVlan(u"mirror-vlan"_s, &port.mirror.vlan);
    } else if (parsed.isSet(u"mirror"_s)) {
        port.use = PortUse::Mirror;
        const Result<MirrorSource> source = parseMirrorCard(parsed.value(u"mirror"_s));
        if (!source) {
            return fail(source.error());
        }
        port.mirror = *source;
    }
    if (!read) {
        return fail(read.error());
    }
    return port;
}

} // namespace

Result<VmManager::NicLink> parseNicLink(const Parsed &parsed, const QString &typeOption)
{
    VmManager::NicLink link;
    link.bridge = parsed.value(u"bridge"_s);
    link.network = parsed.value(u"network"_s);
    link.hostInterface = parsed.value(u"host-interface"_s);
    if (parsed.isSet(typeOption)) {
        const Result<NicBackend> type =
            parseChoice(parsed.value(typeOption), QList<NicBackend>{NicBackend::Passt, NicBackend::Bridge, NicBackend::Internal, NicBackend::None});
        if (!type) {
            return fail(type.error());
        }
        link.backend = *type;
    } else if (parsed.isSet(u"bridge"_s)) {
        link.backend = NicBackend::Bridge;
    } else if (parsed.isSet(u"network"_s)) {
        link.backend = NicBackend::Internal;
    }
    if (parsed.isSet(u"bridge"_s) != (link.backend == NicBackend::Bridge)) {
        return fail(ErrorCode::Usage, i18n("A bridge needs --bridge with its name, and nothing else does."));
    }
    if (parsed.isSet(u"network"_s) != (link.backend == NicBackend::Internal)) {
        return fail(ErrorCode::Usage, i18n("An internal network needs --network with its name, and nothing else does."));
    }
    const Result<NetworkPort> port = parsePort(parsed);
    if (!port) {
        return fail(port.error());
    }
    link.port = *port;
    if (link.port != NetworkPort{} && link.backend != NicBackend::Internal) {
        return fail(ErrorCode::Usage, i18n("A VLAN, a trunk and a mirror port belong to an internal network."));
    }
    if (parsed.isSet(u"host-interface"_s) && link.backend != NicBackend::Internal) {
        return fail(ErrorCode::Usage, i18n("--host-interface belongs to an internal network."));
    }
    return link;
}

int confirm(const Parsed &parsed, const QString &question)
{
    if (parsed.isSet(u"yes"_s)) {
        return Exit::Success;
    }
    if (::isatty(STDIN_FILENO) == 0) {
        err() << u"plasma-vm: "_s << i18n("This needs confirmation. Run it on a terminal, or add --yes.") << u"\n"_s;
        err().flush();
        return Exit::Usage;
    }
    out() << question << u" "_s << i18nc("prompt: answer y for yes, anything else for no", "[y/N]") << u" "_s;
    out().flush();
    QTextStream input(stdin);
    const QString answer = input.readLine().trimmed().toLower();
    if (answer == u"y"_s || answer == i18nc("short answer for yes", "y")) {
        return Exit::Success;
    }
    out() << i18n("Nothing was changed.") << u"\n"_s;
    out().flush();
    return Exit::Failure;
}

int agreeToThings(const Parsed &parsed, const KnownVm &vm)
{
    const QStringList things = LocalAccess::open(vm.folder, vm.validConfig());
    if (things.isEmpty()) {
        return Exit::Success;
    }
    if (const int answer = confirm(parsed, LocalAccess::question(vm.validConfig().name, things) + u'\n' + i18n("Do you agree?")); answer != Exit::Success) {
        return answer;
    }
    const Status agreed = LocalAccess::agree(vm.folder, vm.validConfig());
    return agreed ? Exit::Success : reportError(agreed.error());
}

TaskControl terminalProgress(const QString &what)
{
    TaskControl control;
    if (isatty(STDERR_FILENO) != 0) {
        control.progress = [what](int percent) {
            err() << u"\r"_s << i18nc("what happens, how far it is", "%1: %2%", what, percent) << (percent >= 100 ? u"\n"_s : QString());
            err().flush();
        };
    }
    return control;
}

Result<World> loadWorld()
{
    return Inventory::load();
}

Result<KnownVm> findVm(const World &world, const QString &reference)
{
    QList<KnownVm> matches;
    if (reference.contains(u'/')) {
        const QString folder = QDir::cleanPath(QDir(reference).absolutePath());
        for (const KnownVm &vm : world.discovery.vms) {
            if (vm.folder == folder) {
                matches.append(vm);
            }
        }
        if (matches.isEmpty()) {
            return fail(ErrorCode::NotFound, i18n("%1 is not a known virtual machine folder. Register it first: plasma-vm register %1", folder));
        }
        return matches.constFirst();
    }

    const QString folded = reference.toCaseFolded();
    for (const KnownVm &vm : world.discovery.vms) {
        if (!vm.config) {
            // A VM whose configuration cannot be read is still found by its folder name.
            if (QFileInfo(vm.folder).fileName().toCaseFolded() == folded) {
                matches.append(vm);
            }
            continue;
        }
        const QString uuid = Paths::uuidText(vm.config->uuid);
        if (vm.config->name.toCaseFolded() == folded || uuid == folded || (folded.size() >= 8 && uuid.startsWith(folded))) {
            matches.append(vm);
        }
    }
    if (matches.isEmpty()) {
        return fail(ErrorCode::NotFound, i18n("There is no virtual machine \"%1\". See: plasma-vm list", reference));
    }
    if (matches.size() > 1) {
        QStringList folders;
        for (const KnownVm &vm : std::as_const(matches)) {
            folders.append(vm.folder);
        }
        return fail(ErrorCode::Usage, i18n("\"%1\" matches more than one virtual machine. Use the folder path instead:", reference), folders);
    }
    return matches.constFirst();
}

Result<KnownVm> findReadableVm(const World &world, const QString &reference)
{
    Result<KnownVm> vm = findVm(world, reference);
    if (!vm) {
        return vm;
    }
    if (!vm->config) {
        Error error = vm->error.value_or(Error{ErrorCode::InvalidConfig, i18n("The configuration cannot be read."), {}});
        error.message = i18n("%1: %2", vm->folder, error.message);
        return fail(error);
    }
    return vm;
}

namespace
{

constexpr std::array HeldSignals{SIGINT, SIGTERM, SIGHUP};

} // namespace

bool SignalsHeld::isPending()
{
    sigset_t pending;
    return sigpending(&pending) == 0 && std::ranges::any_of(HeldSignals, [&pending](int signal) {
               return sigismember(&pending, signal) == 1;
           });
}

SignalsHeld::SignalsHeld()
{
    sigset_t held;
    sigemptyset(&held);
    for (const int signal : HeldSignals) {
        sigaddset(&held, signal);
    }
    pthread_sigmask(SIG_BLOCK, &held, &m_before);
}

SignalsHeld::~SignalsHeld()
{
    pthread_sigmask(SIG_SETMASK, &m_before, nullptr);
}

void applyToRunning(const KnownVm &vm, const VmConfig &config)
{
    const SignalsHeld held;
    if (!isRunningFromFolder(vm)) {
        return;
    }
    KnownVm changed = vm;
    changed.config = config;
    const Result<HotplugReport> report = Hotplug::apply(changed);
    const QStringList applied = report ? report->applied : QStringList();
    for (const QString &line : applied) {
        out() << i18n("In the running VM: %1", line) << u"\n"_s;
    }
    const QStringList waiting = report ? report->waiting : QStringList{report.error().fullText()};
    if (!waiting.isEmpty()) {
        out() << i18n("%1 is running; the change applies at its next start.", config.name) << u"\n"_s;
        for (const QString &line : waiting) {
            out() << u"  "_s << line << u"\n"_s;
        }
    }
    out().flush();
}

Result<Target> loadTarget(const QString &reference)
{
    Result<World> world = loadWorld();
    if (!world) {
        return fail(world.error());
    }
    Result<KnownVm> vm = findReadableVm(*world, reference);
    if (!vm) {
        return fail(vm.error());
    }
    Target target;
    target.world = std::move(*world);
    target.vm = std::move(*vm);
    target.config = target.vm.validConfig();
    return target;
}

int saveAndReport(const Target &target, VmConfig &config, const QString &message)
{
    if (const Status agreed = LocalAccess::agreeToAdded(target.vm.folder, target.vm.validConfig(), config); !agreed) {
        return reportError(agreed.error());
    }
    if (const Status saved = VmStore::save(target.vm.folder, config); !saved) {
        return reportError(saved.error());
    }
    out() << message << u"\n"_s;
    applyToRunning(target.vm, config);
    out().flush();
    return Exit::Success;
}

QString formatMemory(qint64 sizeMiB)
{
    if (sizeMiB >= 1024 && sizeMiB % 1024 == 0) {
        return i18nc("memory size in gibibytes", "%1 GiB", sizeMiB / 1024);
    }
    return i18nc("memory size in mebibytes", "%1 MiB", sizeMiB);
}

Result<bool> parseBool(const QString &text)
{
    const QString lower = text.trimmed().toLower();
    if (lower == u"on"_s || lower == u"yes"_s || lower == u"true"_s || lower == u"1"_s) {
        return true;
    }
    if (lower == u"off"_s || lower == u"no"_s || lower == u"false"_s || lower == u"0"_s) {
        return false;
    }
    return fail(ErrorCode::Usage, i18n("\"%1\" is not on or off.", text));
}

} // namespace PlasmaVm::Cli
