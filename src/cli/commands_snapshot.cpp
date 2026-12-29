// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Commands for snapshots (SNAP-13).

#include "common.h"

#include "lifecycle/vmcontrol.h"
#include "registry/localaccess.h"
#include "snapshot/snapshots.h"

#include <KLocalizedString>

#include <QJsonArray>
#include <QLocale>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Cli
{

namespace
{

struct Target {
    World world;
    KnownVm vm;
    SnapshotIndex index;
};

Result<Target> loadTarget(const QString &reference)
{
    Result<World> world = loadWorld();
    if (!world) {
        return fail(world.error());
    }
    const Result<KnownVm> vm = findReadableVm(*world, reference);
    if (!vm) {
        return fail(vm.error());
    }
    Result<SnapshotIndex> index = Snapshots::list(vm->folder);
    if (!index) {
        return fail(index.error());
    }
    return Target{std::move(*world), *vm, std::move(*index)};
}

struct Chosen {
    Target target;
    Snapshot snapshot;
};

/// The VM and the snapshot that the first two words of a command name.
Result<Chosen> loadChosen(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return fail(target.error());
    }
    const Result<Snapshot> snapshot = target->index.lookUp(parsed.positional.at(1));
    if (!snapshot) {
        return fail(snapshot.error());
    }
    return Chosen{std::move(*target), *snapshot};
}

void printNotes(const QStringList &notes)
{
    for (const QString &note : notes) {
        out() << i18n("Note: %1", note) << u"\n"_s;
    }
}

int runList(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    if (parsed.json()) {
        QJsonArray array;
        for (const Snapshot &snapshot : target->index.snapshots) {
            array.append(QJsonObject{
                {u"id"_s, snapshot.id},
                {u"name"_s, snapshot.name},
                {u"description"_s, snapshot.description},
                {u"created"_s, snapshot.created.toString(Qt::ISODate)},
                {u"parent"_s, snapshot.parent},
                {u"hasState"_s, snapshot.hasState},
                {u"automatic"_s, snapshot.automatic},
                {u"current"_s, snapshot.id == target->index.current},
            });
        }
        printJson(QJsonObject{{u"snapshots"_s, array}});
        return Exit::Success;
    }
    if (target->index.snapshots.isEmpty()) {
        out() << i18n("%1 has no snapshots.", target->vm.validConfig().name) << u"\n"_s;
        out().flush();
        return Exit::Success;
    }
    QList<QStringList> rows{{i18n("NAME"), i18n("ID"), i18n("CREATED"), i18n("RUNNING STATE"), i18n("AUTOMATIC"), i18n("AFTER"), i18n("PRESENT")}};
    for (const Snapshot &snapshot : target->index.snapshots) {
        const Snapshot *parent = target->index.find(snapshot.parent);
        rows.append({
            snapshot.name,
            snapshot.id,
            QLocale().toString(snapshot.created.toLocalTime(), QLocale::ShortFormat),
            snapshot.hasState ? i18n("yes") : i18n("no"),
            snapshot.automatic ? i18n("yes") : i18n("no"),
            parent != nullptr ? parent->name : u"-"_s,
            snapshot.id == target->index.current ? u"*"_s : QString(),
        });
    }
    printTable(rows);
    return Exit::Success;
}

int runTake(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const Snapshots::Request request{parsed.positional.at(1), parsed.value(u"description"_s), parsed.isSet(u"state"_s)};
    const SignalsHeld held;
    const Result<Snapshots::Outcome> taken = Snapshots::take(target->vm, request);
    if (!taken) {
        return reportError(taken.error());
    }
    out() << i18n("Took the snapshot \"%1\" (%2).", taken->snapshot.name, taken->snapshot.id) << u"\n"_s;
    printNotes(taken->notes);
    out().flush();
    return Exit::Success;
}

int runRestore(const Parsed &parsed)
{
    const Result<Chosen> chosen = loadChosen(parsed);
    if (!chosen) {
        return reportError(chosen.error());
    }
    const KnownVm &vm = chosen->target.vm;
    if (const int answer =
            confirm(parsed,
                    i18n("Put %1 back to \"%2\"? What it has now is lost, unless there is a snapshot of it.", vm.validConfig().name, chosen->snapshot.name));
        answer != Exit::Success) {
        return answer;
    }
    const Snapshots::RestoreOptions options{!parsed.isSet(u"disks-only"_s), parsed.isSet(u"force"_s)};
    if (options.useState) {
        const Result<QStringList> things = Snapshots::openThings(vm, chosen->snapshot.id);
        if (!things) {
            return reportError(things.error());
        }
        if (!things->isEmpty()) {
            if (const int answer = confirm(parsed, LocalAccess::question(vm.validConfig().name, *things) + u'\n' + i18n("Do you agree?"));
                answer != Exit::Success) {
                return answer;
            }
            if (const Status agreed = Snapshots::agree(vm, chosen->snapshot.id); !agreed) {
                return reportError(agreed.error());
            }
        }
    }
    const SignalsHeld held;
    const Result<Snapshots::Outcome> restored = Snapshots::restore(vm, chosen->target.world.discovery.vms, chosen->snapshot.id, options);
    if (!restored) {
        return reportError(restored.error());
    }
    out() << i18n("%1 is back at \"%2\".", vm.validConfig().name, chosen->snapshot.name) << u"\n"_s;
    printNotes(restored->notes);
    out().flush();
    return Exit::Success;
}

int runDelete(const Parsed &parsed)
{
    const Result<Chosen> chosen = loadChosen(parsed);
    if (!chosen) {
        return reportError(chosen.error());
    }
    if (const int answer = confirm(parsed, i18n("Delete the snapshot \"%1\"?", chosen->snapshot.name)); answer != Exit::Success) {
        return answer;
    }
    const SignalsHeld held;
    const Result<Snapshots::Outcome> removed = Snapshots::remove(chosen->target.vm, chosen->snapshot.id);
    if (!removed) {
        return reportError(removed.error());
    }
    out() << i18n("Deleted the snapshot \"%1\".", chosen->snapshot.name) << u"\n"_s;
    printNotes(removed->notes);
    out().flush();
    return Exit::Success;
}

int runEdit(const Parsed &parsed)
{
    const Result<Chosen> chosen = loadChosen(parsed);
    if (!chosen) {
        return reportError(chosen.error());
    }
    const QString name = parsed.isSet(u"name"_s) ? parsed.value(u"name"_s) : chosen->snapshot.name;
    const QString description = parsed.isSet(u"description"_s) ? parsed.value(u"description"_s) : chosen->snapshot.description;
    if (const Status changed = Snapshots::edit(chosen->target.vm.folder, chosen->snapshot.id, name, description); !changed) {
        return reportError(changed.error());
    }
    out() << i18n("Saved.") << u"\n"_s;
    out().flush();
    return Exit::Success;
}

} // namespace

QList<CommandSpec> snapshotCommands()
{
    const OptionSpec description{u"description"_s, u"text"_s, i18n("Text to remember what it is for.")};
    return {
        CommandSpec{{u"snapshot"_s, u"list"_s}, u"<vm>"_s, 1, 1, i18n("List the snapshots of a virtual machine."), {jsonOption()}, runList},
        CommandSpec{{u"snapshot"_s, u"take"_s},
                    u"<vm> <name>"_s,
                    2,
                    2,
                    i18n("Take a snapshot of the disks and settings, also while the virtual machine runs."),
                    {OptionSpec{u"state"_s, {}, i18n("Keep the memory of the running guest too, so that it can go on from there.")}, description},
                    runTake},
        CommandSpec{{u"snapshot"_s, u"restore"_s},
                    u"<vm> <snapshot>"_s,
                    2,
                    2,
                    i18n("Put a virtual machine back to a snapshot. What it has now is lost."),
                    {OptionSpec{u"disks-only"_s, {}, i18n("Leave the running state of the snapshot alone and stay off.")},
                     OptionSpec{u"force"_s, {}, i18n("Power off a virtual machine that runs.")},
                     yesOption()},
                    runRestore},
        CommandSpec{{u"snapshot"_s, u"delete"_s},
                    u"<vm> <snapshot>"_s,
                    2,
                    2,
                    i18n("Delete a snapshot. The others and the present state stay."),
                    {yesOption()},
                    runDelete},
        CommandSpec{{u"snapshot"_s, u"edit"_s},
                    u"<vm> <snapshot>"_s,
                    2,
                    2,
                    i18n("Change the name or the description of a snapshot."),
                    {OptionSpec{u"name"_s, u"name"_s, i18n("The new name.")}, description},
                    runEdit},
    };
}

} // namespace PlasmaVm::Cli
