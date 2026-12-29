// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Commands that start, stop and talk to running virtual machines.

#include "browse/browsing.h"
#include "common.h"
#include "console.h"
#include "password.h"

#include "config/vmstore.h"
#include "host/hostcheck.h"
#include "keyboard/keyboardlayouts.h"
#include "keyboard/texttyper.h"
#include "lifecycle/autostart.h"
#include "lifecycle/grouporder.h"
#include "lifecycle/guestcommand.h"
#include "lifecycle/guestcontrol.h"
#include "lifecycle/launchplan.h"
#include "lifecycle/otherviewer.h"
#include "lifecycle/throwaway.h"
#include "lifecycle/vmcontrol.h"
#include "manage/groupexport.h"
#include "manage/vmexport.h"
#include "qemu/commandline.h"
#include "registry/groups.h"
#include "util/paths.h"
#include "util/process.h"

#include <KFormat>
#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QThread>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Cli
{

namespace
{

struct Target {
    World world;
    KnownVm vm;
};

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
    return target;
}

/// As loadTarget(), for commands that act on a running VM. A copied folder has the same
/// identity as its original, so without this check the original would be acted on.
Result<Target> loadControlTarget(const QString &reference)
{
    Result<Target> target = loadTarget(reference);
    if (target && target->vm.duplicateUuid && !isRunningFromFolder(target->vm)) {
        return fail(ErrorCode::WrongState, i18n("The virtual machine in %1 is not running.", target->vm.folder));
    }
    return target;
}

int attachConsole(const KnownVm &vm, int serialIndex)
{
    const VmConfig &config = vm.validConfig();
    if (serialIndex < 0 || serialIndex >= config.serials.size()) {
        return reportError(Error{ErrorCode::NotFound, i18n("%1 has no serial port %2.", config.name, serialIndex), {}});
    }
    if (const SerialConfig &serial = config.serials.at(serialIndex); serial.backend == SerialBackend::Host) {
        return reportError(Error{ErrorCode::WrongState,
                                 i18n("%1 of %2 is the serial port %3 of this computer, so there is no console for it.", serial.id, config.name, serial.device),
                                 {}});
    }
    const Result<QString> runtimeDir = Paths::runtimeDir(config.uuid);
    if (!runtimeDir) {
        return reportError(runtimeDir.error());
    }
    const QString socket = CommandLine::serialSocket(*runtimeDir, config.serials.at(serialIndex).id);
    if (!QFileInfo::exists(socket)) {
        return reportError(Error{ErrorCode::WrongState, i18n("%1 is not running.", config.name), {}});
    }
    if (const Status done = runConsole(socket); !done) {
        return reportError(done.error());
    }
    return Exit::Success;
}

int runStart(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    if (const int agreed = agreeToThings(parsed, target->vm); agreed != Exit::Success) {
        return agreed;
    }
    if (const QString silent = target->vm.config ? HostCheck::soundWarning(*target->vm.config) : QString(); !silent.isEmpty()) {
        err() << i18n("Warning: %1", silent) << u"\n"_s;
    }
    if (parsed.isSet(u"remember"_s)) {
        Password::rememberNext();
    }
    const bool throwaway = parsed.isSet(u"throwaway"_s);
    if (const QStringList kept = throwaway ? Throwaway::unprotected(target->vm.validConfig()) : QStringList(); !kept.isEmpty()) {
        if (const int answer = confirm(parsed, Throwaway::question(target->vm.validConfig().name, kept) + u'\n' + i18n("Start it anyway?"));
            answer != Exit::Success) {
            return answer;
        }
    }
    const auto start = [&target, throwaway] {
        return VmControl::start(target->vm, target->world.discovery.vms, {}, throwaway ? VmControl::Keep::Nothing : VmControl::Keep::Changes);
    };
    Status started = start();
    if (!started && started.error().code == ErrorCode::FilesOpen) {
        if (const int answer = confirm(parsed, started.error().message + u'\n' + i18n("Close them and start?")); answer != Exit::Success) {
            return answer;
        }
        const Status ended = Browsing::endFor(target->vm);
        started = ended ? start() : ended;
    }
    if (!started) {
        return reportError(started.error());
    }
    if (parsed.isSet(u"console"_s)) {
        return attachConsole(target->vm, 0);
    }
    out() << i18n("%1 is running.", target->vm.validConfig().name) << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int runStop(const Parsed &parsed)
{
    const Result<Target> target = loadControlTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    if (const Status stopped = VmControl::stop(target->vm, parsed.isSet(u"force"_s)); !stopped) {
        return reportError(stopped.error());
    }
    const Result<LastExit> lastExit = LastExit::load(target->vm.folder);
    if (lastExit) {
        out() << i18n("%1 is stopped. %2", target->vm.validConfig().name, lastExit->summary()) << u"\n"_s;
    } else {
        out() << i18n("%1 is stopped.", target->vm.validConfig().name) << u"\n"_s;
    }
    out().flush();
    return Exit::Success;
}

int runGroupList(const Parsed &parsed)
{
    const Result<World> world = loadWorld();
    const Result<Groups> groups = Groups::load();
    if (!world || !groups) {
        return reportError(world ? groups.error() : world.error());
    }
    QList<QStringList> rows{{i18nc("column", "GROUP"), i18nc("column", "VIRTUAL MACHINES")}};
    QJsonArray list;
    const QStringList names = groups->names();
    for (const QString &name : names) {
        QStringList members;
        QJsonArray order;
        const QList<KnownVm> sequence = GroupOrder::members(*groups, name, world->discovery.vms);
        for (const KnownVm &vm : sequence) {
            const GroupStep step = groups->stepOf(vm.validConfig().uuid);
            members.append(vm.validConfig().name);
            order.append(QJsonObject{{u"vm"_s, vm.validConfig().name},
                                     {u"position"_s, step.position},
                                     {u"waitSec"_s, step.waitSec},
                                     {u"waitForAgent"_s, step.waitForAgent}});
        }
        const bool ordered = groups->hasOrder(name);
        rows.append({name, members.join(ordered ? u" > "_s : u", "_s)});
        list.append(QJsonObject{{u"name"_s, name}, {u"vms"_s, QJsonArray::fromStringList(members)}, {u"ordered"_s, ordered}, {u"order"_s, order}});
    }
    if (parsed.json()) {
        printJson(QJsonObject{{u"groups"_s, list}});
    } else if (!names.isEmpty()) {
        printTable(rows);
    }
    return Exit::Success;
}

int runGroupSet(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    // Without a name the VM leaves its group.
    const QString group = parsed.positional.value(1);
    const Status done = Groups::change([&](Groups &groups) {
        return groups.assign(target->vm.validConfig().uuid, group);
    });
    return done ? Exit::Success : reportError(done.error());
}

int runGroupRename(const Parsed &parsed)
{
    const Status done = Groups::change([&parsed](Groups &groups) {
        return groups.rename(parsed.positional.at(0), parsed.positional.at(1));
    });
    return done ? Exit::Success : reportError(done.error());
}

int runGroupDissolve(const Parsed &parsed)
{
    const Status done = Groups::change([&parsed](Groups &groups) {
        return groups.dissolve(parsed.positional.at(0));
    });
    return done ? Exit::Success : reportError(done.error());
}

/// Does the same with every VM of a group that is in state @p from. Without an order it goes on after one that
/// fails; with one, the rest is left alone (ORD-2).
int forGroup(const Parsed &parsed, VmState from, int (*command)(const Parsed &))
{
    const Result<World> world = loadWorld();
    const Result<Groups> groups = Groups::load();
    if (!world || !groups) {
        return reportError(world ? groups.error() : world.error());
    }
    const QString name = groups->find(parsed.positional.at(0));
    if (name.isEmpty()) {
        return reportError(Error{ErrorCode::NotFound, i18n("There is no group \"%1\".", parsed.positional.at(0)), {}});
    }
    QList<KnownVm> members = GroupOrder::members(*groups, name, world->discovery.vms);
    members.removeIf([from](const KnownVm &vm) {
        return VmControl::state(*vm.config).value_or(from) != from;
    });
    const bool starts = from == VmState::Stopped;
    const bool ordered = groups->hasOrder(name);
    if (const Status possible = starts ? GroupOrder::check(*groups, members) : Status(); !possible) {
        return reportError(possible.error());
    }
    if (ordered && !starts) {
        std::ranges::reverse(members);
    }
    int code = Exit::Success;
    for (qsizetype i = 0; i < members.size(); ++i) {
        const KnownVm &vm = members.at(i);
        Parsed one = parsed;
        one.positional = {vm.folder};
        int done = command(one);
        if (done == Exit::Success && starts && i + 1 < members.size()) {
            if (const Status waited = GroupOrder::waitAfter(vm, groups->stepOf(vm.validConfig().uuid)); !waited) {
                done = reportError(waited.error());
            }
        }
        if (done == Exit::Success) {
            continue;
        }
        code = done;
        if (ordered) {
            QStringList others;
            std::ranges::transform(members.sliced(i + 1), std::back_inserter(others), [](const KnownVm &other) {
                return other.validConfig().name;
            });
            const Error reason{ErrorCode::Failure, starts ? i18n("The start failed.") : i18n("The shutdown failed."), {}};
            reportError(GroupOrder::stoppedAt(vm.validConfig().name, reason, others));
            break;
        }
    }
    return code;
}

int runGroupStart(const Parsed &parsed)
{
    return forGroup(parsed, VmState::Stopped, runStart);
}

int runGroupStop(const Parsed &parsed)
{
    return forGroup(parsed, VmState::Running, runStop);
}

int runGroupExport(const Parsed &parsed)
{
    const Result<World> world = loadWorld();
    const Result<Groups> groups = Groups::load();
    if (!world || !groups) {
        return reportError(world ? groups.error() : world.error());
    }
    const QString name = groups->find(parsed.positional.at(0));
    if (name.isEmpty()) {
        return reportError(Error{ErrorCode::NotFound, i18n("There is no group \"%1\".", parsed.positional.at(0)), {}});
    }
    const QList<KnownVm> vms = GroupOrder::members(*groups, name, world->discovery.vms);
    QString file = QFileInfo(parsed.positional.at(1)).absoluteFilePath();
    if (QFileInfo(file).isDir()) {
        file = QDir(file).filePath(QString(name).replace(u'/', u'-') + VmExport::FileSuffix);
    }
    if (QFileInfo::exists(file)) {
        if (const int answer = confirm(parsed, i18n("Replace the file %1?", file)); answer != Exit::Success) {
            return answer;
        }
    }
    for (const KnownVm &vm : vms) {
        if (const int agreed = agreeToThings(parsed, vm); agreed != Exit::Success) {
            return agreed;
        }
    }
    if (const QStringList left = GroupExport::leftOut(vms); !left.isEmpty()) {
        out() << i18n("Not in the file:") << u"\n  "_s << left.join(u"\n  "_s) << u"\n"_s;
        out().flush();
    }
    if (const Status done = GroupExport::exportTo(name, vms, *groups, file, terminalProgress(i18n("Exporting"))); !done) {
        return reportError(done.error());
    }
    out() << i18n("%1 is in %2 (%3)", name, file, KFormat().formatByteSize(static_cast<double>(QFileInfo(file).size()))) << u"\n"_s;
    out().flush();
    return Exit::Success;
}

/// "group order <group>" forgets it, and with names of VMs they get that order.
int runGroupOrder(const Parsed &parsed)
{
    QList<QUuid> vms;
    const QStringList references = parsed.positional.sliced(1);
    for (const QString &reference : references) {
        const Result<Target> target = loadTarget(reference);
        if (!target) {
            return reportError(target.error());
        }
        if (vms.contains(target->vm.validConfig().uuid)) {
            return reportError(Error{ErrorCode::Usage, i18n("%1 is there twice.", target->vm.validConfig().name), {}});
        }
        vms.append(target->vm.validConfig().uuid);
    }
    const Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    const Status done = Groups::change([&](Groups &groups) -> Status {
        const QString name = groups.find(parsed.positional.at(0));
        if (name.isEmpty()) {
            return fail(ErrorCode::NotFound, i18n("There is no group \"%1\".", parsed.positional.at(0)));
        }
        const bool all = std::ranges::all_of(vms, [&](const QUuid &vm) {
            return groups.groupOf(vm) == name;
        });
        if (!all) {
            return fail(ErrorCode::WrongState, i18n("Only virtual machines of the group %1 can be in its order.", name));
        }
        // Those that are not named have no place, and come after the others.
        const QList<KnownVm> members = GroupOrder::members(groups, name, world->discovery.vms);
        for (const KnownVm &vm : members) {
            if (vms.contains(vm.config->uuid)) {
                continue;
            }
            GroupStep step = vms.isEmpty() ? GroupStep() : groups.stepOf(vm.config->uuid);
            step.position = 0;
            if (const Status set = groups.setStep(vm.config->uuid, step); !set) {
                return set;
            }
        }
        return GroupOrder::arrange(groups, vms);
    });
    return done ? Exit::Success : reportError(done.error());
}

int runGroupWait(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QString &wait = parsed.positional.at(1);
    bool isNumber = false;
    const int seconds = wait.toInt(&isNumber);
    if (!isNumber && wait != "agent"_L1) {
        return reportError(Error{ErrorCode::Usage, i18n("The wait is a number of seconds, or \"agent\"."), {}});
    }
    const Status done = Groups::change([&](Groups &groups) {
        const QUuid vm = target->vm.validConfig().uuid;
        GroupStep step = groups.stepOf(vm);
        step.waitSec = seconds;
        step.waitForAgent = !isNumber;
        return groups.setStep(vm, step);
    });
    return done ? Exit::Success : reportError(done.error());
}

int simpleControl(const Parsed &parsed, Status (*action)(const KnownVm &), const KLocalizedString &message)
{
    const Result<Target> target = loadControlTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    if (const Status done = action(target->vm); !done) {
        return reportError(done.error());
    }
    out() << message.subs(target->vm.validConfig().name).toString() << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int runPause(const Parsed &parsed)
{
    return simpleControl(parsed, VmControl::pause, ki18n("%1 is paused."));
}

int runResume(const Parsed &parsed)
{
    return simpleControl(parsed, VmControl::resume, ki18n("%1 is running."));
}

int runReset(const Parsed &parsed)
{
    return simpleControl(parsed, VmControl::reset, ki18n("%1 was reset."));
}

int runBalloon(const Parsed &parsed)
{
    const Result<Target> target = loadControlTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QString text = parsed.positional.at(1);
    qint64 sizeMiB = target->vm.validConfig().memory.sizeMiB;
    if (text != u"full"_s) {
        const Result<qint64> bytes = parseSize(text, u'M');
        if (!bytes) {
            return reportError(bytes.error());
        }
        sizeMiB = *bytes / (1024LL * 1024);
    }
    if (const Status asked = VmControl::setGuestMemory(target->vm, sizeMiB); !asked) {
        return reportError(asked.error());
    }
    out() << i18n("%1 was asked to do with %2 MiB of memory.", target->vm.validConfig().name, sizeMiB) << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int runConsoleCommand(const Parsed &parsed)
{
    const Result<Target> target = loadControlTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    int serialIndex = 0;
    if (parsed.isSet(u"serial"_s)) {
        bool ok = false;
        serialIndex = parsed.value(u"serial"_s).toInt(&ok);
        if (!ok) {
            return reportError(Error{ErrorCode::Usage, i18n("--serial needs a number."), {}});
        }
    }
    return attachConsole(target->vm, serialIndex);
}

int runScreenshot(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const Status saved = GuestControl::screenshot(target->vm, parsed.positional.at(1));
    return saved ? Exit::Success : reportError(saved.error());
}

int runViewer(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const Status opened = OtherViewer::open(target->vm);
    return opened ? Exit::Success : reportError(opened.error());
}

int runSendKeys(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QStringList combinations = parsed.positional.mid(1);
    for (const QString &combination : combinations) {
        // Checked first, so a typing mistake does not leave half of the keys sent.
        if (const Result<QStringList> keys = GuestControl::parseKeys(combination); !keys) {
            return reportError(keys.error());
        }
    }
    for (const QString &combination : combinations) {
        if (const Status sent = GuestControl::sendKeys(target->vm, combination); !sent) {
            return reportError(sent.error());
        }
        // QEMU releases the keys after 100 ms and refuses nothing meanwhile, but the next
        // combination would mix with this one.
        QThread::msleep(150);
    }
    return Exit::Success;
}

/// The text to type: the argument, or everything on standard input, where no other program can see it.
Result<QString> textToType(const Parsed &parsed)
{
    if (parsed.positional.size() > 1) {
        return parsed.positional.at(1);
    }
    QFile input;
    if (!input.open(stdin, QIODevice::ReadOnly)) {
        return fail(ErrorCode::Io, i18n("Cannot read the text from standard input."));
    }
    // One character has at most four bytes.
    QByteArray data = input.read(GuestControl::MaxTypedCharacters * 4 + 2);
    // `echo text |` adds a line break that nobody asked for (KEY-5).
    if (data.endsWith('\n')) {
        data.chop(1);
    }
    return QString::fromUtf8(data);
}

/// Options go before the "--"; everything after it is the command.
int runInGuest(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QStringList command = parsed.positional.sliced(1);
    const SignalsHeld held;
    TaskControl control;
    control.cancelled = SignalsHeld::isPending;
    const Result<GuestCommand::Outcome> outcome = parsed.isSet(u"shell"_s) ? GuestCommand::runLine(target->vm, command.join(u' '), control)
                                                                           : GuestCommand::run(target->vm, command.constFirst(), command.sliced(1), control);
    if (!outcome) {
        return reportError(outcome.error());
    }
    if (parsed.isSet(u"json"_s)) {
        printJson(QJsonObject{{u"exitCode"_s, outcome->exitCode},
                              {u"signal"_s, outcome->signal ? QJsonValue(*outcome->signal) : QJsonValue()},
                              {u"output"_s, QString::fromUtf8(outcome->output)},
                              {u"errors"_s, QString::fromUtf8(outcome->errors)},
                              {u"cut"_s, outcome->isCut}});
        return Exit::Success;
    }
    const auto write = [raw = parsed.isSet(u"raw"_s)](FILE *to, const QByteArray &bytes) {
        const QByteArray text = raw ? bytes : GuestCommand::readable(bytes).toUtf8();
        (void)std::fwrite(text.constData(), 1, static_cast<std::size_t>(text.size()), to);
        (void)std::fflush(to);
    };
    write(stdout, outcome->output);
    write(stderr, outcome->errors);
    if (outcome->isCut) {
        err() << i18n("There was more output than could be taken over.") << u"\n"_s;
        err().flush();
    }
    // As a shell does it.
    return outcome->signal ? 128 + *outcome->signal : static_cast<quint8>(outcome->exitCode);
}

int runType(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    VmConfig config = target->vm.validConfig();
    QString layout = parsed.value(u"layout"_s);
    if (layout.isEmpty()) {
        layout = config.input.keyboardLayout.isEmpty() ? KeyboardLayouts::ofThisComputer() : config.input.keyboardLayout;
    }
    const Result<TextTyper> typer = TextTyper::forLayout(layout);
    if (!typer) {
        return reportError(typer.error());
    }
    Result<QString> text = textToType(parsed);
    if (!text) {
        return reportError(text.error());
    }
    if (parsed.isSet(u"enter"_s)) {
        *text += u'\n';
    }
    if (text->size() > GuestControl::MaxTypedCharacters) {
        return reportError(
            Error{ErrorCode::Usage, i18n("The text is too long. At most %1 characters can be typed at once.", GuestControl::MaxTypedCharacters), {}});
    }
    const TextTyper::Keys keys = typer->keysFor(*text);
    if (!keys.missing.isEmpty()) {
        return reportError(Error{ErrorCode::Usage,
                                 i18n("Nothing was typed. The keyboard layout %1 has no keys for: %2", layout, keys.missing.join(u' ')),
                                 {i18n("Choose the layout of the guest with --layout. \"plasma-vm keyboard-layouts\" lists them.")}});
    }
    if (parsed.isSet(u"layout"_s) && layout != config.input.keyboardLayout) {
        config.input.keyboardLayout = std::move(layout);
        if (const Status saved = VmStore::save(target->vm.folder, config); !saved) {
            return reportError(saved.error());
        }
    }
    // Otherwise Ctrl+C could leave a key down in the guest (KEY-6).
    const SignalsHeld held;
    TaskControl control;
    control.cancelled = SignalsHeld::isPending;
    const Status typed = GuestControl::typeKeys(target->vm, keys.presses, control);
    return typed ? Exit::Success : reportError(typed.error());
}

int runKeyboardLayouts(const Parsed &parsed)
{
    const QList<KeyboardLayout> layouts = KeyboardLayouts::all();
    if (parsed.json()) {
        QJsonArray array;
        for (const KeyboardLayout &layout : layouts) {
            array.append(QJsonObject{{u"id"_s, layout.id}, {u"name"_s, layout.name}});
        }
        printJson(QJsonObject{{u"keyboardLayouts"_s, array}, {u"thisComputer"_s, KeyboardLayouts::ofThisComputer()}});
        return Exit::Success;
    }
    QList<QStringList> rows{{i18n("LAYOUT"), i18n("NAME")}};
    for (const KeyboardLayout &layout : layouts) {
        rows.append({layout.id, layout.name});
    }
    printTable(rows);
    return Exit::Success;
}

int runShowCommand(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const VmConfig &config = target->vm.validConfig();
    const Result<QString> runtimeDir = Paths::runtimeDir(config.uuid);
    if (!runtimeDir) {
        return reportError(runtimeDir.error());
    }
    const GenContext context = generationContext(config, target->vm.folder, *runtimeDir);
    const QList<HelperCommand> helpers = CommandLine::helperCommands(config, context, helperPrograms());
    const QString qemuProgram = Paths::qemuBinary().isEmpty() ? u"qemu-system-x86_64"_s : Paths::qemuBinary();
    const QStringList qemuArguments = CommandLine::qemuArguments(config, context);

    if (parsed.json()) {
        QJsonArray helperArray;
        for (const HelperCommand &helper : helpers) {
            helperArray.append(
                QJsonObject{{u"name"_s, helper.name}, {u"command"_s, QJsonArray::fromStringList(QStringList{helper.program} + helper.arguments)}});
        }
        printJson(QJsonObject{{u"helpers"_s, helperArray}, {u"qemu"_s, QJsonArray::fromStringList(QStringList{qemuProgram} + qemuArguments)}});
        return Exit::Success;
    }
    if (parsed.isSet(u"shell"_s)) {
        for (const HelperCommand &helper : helpers) {
            const QString line = shellQuote(QStringList{helper.program} + helper.arguments);
            out() << line << u"\n"_s;
        }
        const QString line = shellQuote(QStringList{qemuProgram} + qemuArguments);
        out() << line << u"\n"_s;
    } else {
        for (const HelperCommand &helper : helpers) {
            out() << u"# "_s << helper.name << u"\n"_s << helper.program << u"\n"_s;
            for (const QString &argument : helper.arguments) {
                out() << u"  "_s << argument << u"\n"_s;
            }
        }
        out() << u"# QEMU\n"_s << qemuProgram << u"\n"_s;
        for (const QString &argument : qemuArguments) {
            out() << u"  "_s << argument << u"\n"_s;
        }
    }
    out().flush();
    return Exit::Success;
}

int runAutostartRun(const Parsed &)
{
    const Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    // Nobody is there to answer (STO-13).
    Password::neverAsk();
    int failures = 0;
    int waitSec = 0;
    const QList<KnownVm> sequence = Autostart::startSequence(world->discovery.vms);
    for (const KnownVm &vm : sequence) {
        const Result<VmState> state = VmControl::state(vm.validConfig());
        if (state && *state != VmState::Stopped) {
            continue;
        }
        if (waitSec > 0) {
            QThread::sleep(std::chrono::seconds(waitSec));
            waitSec = 0;
        }
        // One VM failing must not keep the others from starting (LIFE-13).
        if (const Status started = VmControl::start(vm, world->discovery.vms); !started) {
            ++failures;
            err() << u"plasma-vm: "_s << vm.validConfig().name << u": "_s << started.error().fullText() << u"\n"_s;
            err().flush();
        } else {
            out() << i18n("%1 is running.", vm.validConfig().name) << u"\n"_s;
            out().flush();
            waitSec = vm.validConfig().lifecycle.startDelaySec;
        }
    }
    return failures == 0 ? Exit::Success : Exit::Failure;
}

int runAutostartEnable(const Parsed &)
{
    if (const Status enabled = Autostart::enable(); !enabled) {
        return reportError(enabled.error());
    }
    out() << i18n("Virtual machines marked for autostart now start when your user session starts.") << u"\n"_s
          << i18n("To start them at boot, without logging in, also run: loginctl enable-linger") << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int runAutostartDisable(const Parsed &)
{
    if (const Status disabled = Autostart::disable(); !disabled) {
        return reportError(disabled.error());
    }
    out() << i18n("Autostart is switched off.") << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int runAutostartStatus(const Parsed &parsed)
{
    const Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    QStringList marked;
    const QList<KnownVm> sequence = Autostart::startSequence(world->discovery.vms);
    for (const KnownVm &vm : sequence) {
        marked.append(vm.validConfig().name);
    }
    const bool enabled = Autostart::isEnabled();
    if (parsed.json()) {
        printJson(QJsonObject{{u"enabled"_s, enabled}, {u"vms"_s, QJsonArray::fromStringList(marked)}});
        return Exit::Success;
    }
    out() << (enabled ? i18n("Autostart is switched on.") : i18n("Autostart is switched off. Switch it on with: plasma-vm autostart enable")) << u"\n"_s;
    out() << (marked.isEmpty() ? i18n("No virtual machine is marked for autostart.") : i18n("Marked for autostart: %1", marked.join(u", "_s))) << u"\n"_s;
    out().flush();
    return Exit::Success;
}

} // namespace

QList<CommandSpec> lifecycleCommands()
{
    return {
        CommandSpec{{u"start"_s},
                    u"<vm>"_s,
                    1,
                    1,
                    i18n("Start a virtual machine and wait until its guest is running."),
                    {OptionSpec{u"console"_s, {}, i18n("Attach the serial console right after the start.")},
                     OptionSpec{u"remember"_s, {}, i18n("Remember the password of the encrypted disks in KWallet, once it is typed.")},
                     OptionSpec{u"throwaway"_s, {}, i18n("Keep nothing: when the VM is off, its disks, UEFI variables and TPM are as before.")},
                     yesOption()},
                    runStart},
        CommandSpec{{u"stop"_s},
                    u"<vm>"_s,
                    1,
                    1,
                    i18n("Ask the guest to shut down and wait for it; after the VM's shutdown timeout it is powered off."),
                    {OptionSpec{u"force"_s, {}, i18n("Power off at once without asking the guest.")}},
                    runStop},
        CommandSpec{{u"pause"_s}, u"<vm>"_s, 1, 1, i18n("Freeze a running virtual machine."), {}, runPause},
        CommandSpec{{u"resume"_s}, u"<vm>"_s, 1, 1, i18n("Continue a paused virtual machine."), {}, runResume},
        CommandSpec{{u"reset"_s}, u"<vm>"_s, 1, 1, i18n("Reset a running virtual machine, like pressing a reset button."), {}, runReset},
        CommandSpec{{u"balloon"_s},
                    u"<vm> <size>"_s,
                    2,
                    2,
                    i18n("Ask a running guest to do with less memory, such as 2G, until it stops. \"full\" gives everything back. Needs the memory balloon."),
                    {},
                    runBalloon},
        CommandSpec{{u"console"_s},
                    u"<vm>"_s,
                    1,
                    1,
                    i18n("Attach the terminal to the serial console. Leave with Ctrl+]."),
                    {OptionSpec{u"serial"_s, u"number"_s, i18n("Serial port to attach to, counted from 0 (default 0).")}},
                    runConsoleCommand},
        CommandSpec{{u"screenshot"_s}, u"<vm> <file.png>"_s, 2, 2, i18n("Save the screen of a running virtual machine as a PNG image."), {}, runScreenshot},
        CommandSpec{{u"viewer"_s},
                    u"<vm>"_s,
                    1,
                    1,
                    i18n("Open the screen of a running virtual machine in remote-viewer. Needs the setting spice."),
                    {},
                    runViewer},
        CommandSpec{{u"send-keys"_s},
                    u"<vm> <keys>..."_s,
                    2,
                    65,
                    i18n("Press key combinations in a running virtual machine, such as ctrl-alt-delete or ret."),
                    {},
                    runSendKeys},
        CommandSpec{{u"type"_s},
                    u"<vm> [<text>]"_s,
                    1,
                    2,
                    i18n("Type a text into a running virtual machine. Without a text it is read from standard input, where no other program can see it."),
                    {OptionSpec{u"layout"_s, u"layout"_s, i18n("Keyboard layout of the guest, such as us, de or us(intl). It is remembered.")},
                     OptionSpec{u"enter"_s, {}, i18n("Press Enter after the text.")}},
                    runType},
        CommandSpec{{u"run"_s},
                    u"<vm> -- <command> [<argument>...]"_s,
                    2,
                    1000,
                    i18n("Run a command in the guest through the QEMU guest agent, and give its output and exit code."),
                    {OptionSpec{u"shell"_s, {}, i18n("Let the shell of the guest read the command, for \"|\", \">\" and the like.")},
                     OptionSpec{u"raw"_s, {}, i18n("Give the output as it is, also with control characters that change the terminal.")},
                     jsonOption()},
                    runInGuest},
        CommandSpec{{u"keyboard-layouts"_s}, {}, 0, 0, i18n("List the keyboard layouts that \"type\" knows."), {jsonOption()}, runKeyboardLayouts},
        CommandSpec{{u"show-command"_s},
                    u"<vm>"_s,
                    1,
                    1,
                    i18n("Print the exact commands a start would run, without starting anything."),
                    {OptionSpec{u"shell"_s, {}, i18n("Print each command on one line, quoted for a shell.")}, jsonOption()},
                    runShowCommand},
        CommandSpec{{u"group"_s, u"list"_s}, {}, 0, 0, i18n("List the groups of virtual machines."), {jsonOption()}, runGroupList},
        CommandSpec{{u"group"_s, u"set"_s},
                    u"<vm> [<group>]"_s,
                    1,
                    2,
                    i18n("Put a virtual machine in a group, which is made when needed. Without a group it leaves the one it is in."),
                    {},
                    runGroupSet},
        CommandSpec{{u"group"_s, u"rename"_s}, u"<group> <name>"_s, 2, 2, i18n("Give a group another name."), {}, runGroupRename},
        CommandSpec{{u"group"_s, u"dissolve"_s}, u"<group>"_s, 1, 1, i18n("Remove a group. The virtual machines in it stay."), {}, runGroupDissolve},
        CommandSpec{{u"group"_s, u"export"_s},
                    u"<group> <file>"_s,
                    2,
                    2,
                    i18n("Write a group with its virtual machines, networks and order to one file. All of them have to be off."),
                    {yesOption()},
                    runGroupExport},
        CommandSpec{{u"group"_s, u"order"_s},
                    u"<group> [<vm>...]"_s,
                    1,
                    1000,
                    i18n("Set the order in which the virtual machines of a group start. They shut down the other way around. Without names there is no order."),
                    {},
                    runGroupOrder},
        CommandSpec{{u"group"_s, u"wait"_s},
                    u"<vm> <seconds|agent>"_s,
                    2,
                    2,
                    i18n("Set how long its group waits after the start of a virtual machine: a time, or until its guest agent answers."),
                    {},
                    runGroupWait},
        CommandSpec{{u"group"_s, u"start"_s},
                    u"<group>"_s,
                    1,
                    1,
                    i18n("Start the virtual machines of a group, one after another."),
                    {yesOption()},
                    runGroupStart},
        CommandSpec{{u"group"_s, u"stop"_s},
                    u"<group>"_s,
                    1,
                    1,
                    i18n("Shut down the virtual machines of a group, one after another."),
                    {OptionSpec{u"force"_s, {}, i18n("Power off at once without asking the guests.")}},
                    runGroupStop},
        CommandSpec{{u"autostart"_s, u"run"_s}, {}, 0, 0, i18n("Start all virtual machines marked for autostart."), {}, runAutostartRun},
        CommandSpec{{u"autostart"_s, u"enable"_s}, {}, 0, 0, i18n("Run autostart whenever your user session starts."), {}, runAutostartEnable},
        CommandSpec{{u"autostart"_s, u"disable"_s}, {}, 0, 0, i18n("Stop running autostart at session start."), {}, runAutostartDisable},
        CommandSpec{{u"autostart"_s, u"status"_s},
                    {},
                    0,
                    0,
                    i18n("Show whether autostart is on and which virtual machines are marked."),
                    {jsonOption()},
                    runAutostartStatus},
    };
}

} // namespace PlasmaVm::Cli
