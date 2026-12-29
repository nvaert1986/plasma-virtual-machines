// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common.h"

#include "manage/templates.h"
#include "manage/vmcopy.h"
#include "util/process.h"

#include <KLocalizedString>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Cli
{

namespace
{

int change(const Parsed &parsed, bool toTemplate)
{
    const Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    const Result<KnownVm> vm = findReadableVm(*world, parsed.positional.at(0));
    if (!vm) {
        return reportError(vm.error());
    }
    if (toTemplate && !vm->validConfig().isTemplate) {
        out() << i18n("What every virtual machine made from it has in common:") << u"\n"_s;
        const QStringList texts = Templates::advice(*vm);
        for (const QString &text : texts) {
            out() << u"  "_s << text << u"\n"_s;
        }
        out().flush();
        if (const int agreed = confirm(parsed, i18n("Make a template of %1?", vm->validConfig().name)); agreed != Exit::Success) {
            return agreed;
        }
    }
    if (toTemplate && parsed.isSet(u"sysprep"_s)) {
        const Status prepared = Templates::prepareAndChange(*vm);
        return prepared ? Exit::Success : reportError(prepared.error());
    }
    const Status changed = Templates::change(*vm, toTemplate);
    return changed ? Exit::Success : reportError(changed.error());
}

int runMake(const Parsed &parsed)
{
    return change(parsed, true);
}

int runUndo(const Parsed &parsed)
{
    return change(parsed, false);
}

/// The value of an option that is a number, when it is there.
Result<std::optional<int>> readNumber(const Parsed &parsed, const QString &option)
{
    if (!parsed.isSet(option)) {
        return std::nullopt;
    }
    bool ok = false;
    const int number = parsed.value(option).toInt(&ok);
    if (!ok) {
        return fail(ErrorCode::Usage, i18n("--%1 needs a number.", option));
    }
    return number;
}

Result<VmCopy::CloneRequest> readRequest(const Parsed &parsed)
{
    VmCopy::CloneRequest request;
    request.name = parsed.positional.at(1);
    request.location = parsed.value(u"location"_s);
    request.linked = !parsed.isSet(u"full"_s);
    const Result<std::optional<int>> sockets = readNumber(parsed, u"sockets"_s);
    const Result<std::optional<int>> cores = readNumber(parsed, u"cores"_s);
    if (!sockets || !cores) {
        return fail(sockets ? cores.error() : sockets.error());
    }
    request.sockets = *sockets;
    request.cores = *cores;
    if (parsed.isSet(u"memory"_s)) {
        const Result<qint64> bytes = parseSize(parsed.value(u"memory"_s), u'M');
        if (!bytes) {
            return fail(bytes.error());
        }
        request.memoryMiB = *bytes / (1024LL * 1024);
    }
    if (parsed.isSet(u"nic"_s) || parsed.isSet(u"bridge"_s) || parsed.isSet(u"network"_s)) {
        const Result<VmManager::NicLink> link = parseNicLink(parsed, u"nic"_s);
        if (!link) {
            return fail(link.error());
        }
        request.nicLink = *link;
    }
    return request;
}

int runNew(const Parsed &parsed)
{
    const Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    const Result<KnownVm> vm = findReadableVm(*world, parsed.positional.at(0));
    if (!vm) {
        return reportError(vm.error());
    }
    const QString name = vm->validConfig().name;
    if (!vm->validConfig().isTemplate) {
        return reportError(Error{ErrorCode::WrongState, i18n("%1 is not a template. To copy it as it is, use: plasma-vm clone", name), {}});
    }
    Result<VmCopy::CloneRequest> request = readRequest(parsed);
    if (!request) {
        return reportError(request.error());
    }
    if (const int agreed = agreeToThings(parsed, *vm); agreed != Exit::Success) {
        return agreed;
    }
    const VmCopy::ClonePreview preview = VmCopy::preview(*vm);
    if (request->linked && !preview.linkObstacle.isEmpty()) {
        out() << i18n("The new virtual machine gets complete copies of the disks: %1", preview.linkObstacle) << u"\n"_s;
        request->linked = false;
    }
    if (!preview.shared.isEmpty()) {
        out() << i18n("It can also:") << u"\n  "_s << preview.shared.join(u"\n  "_s) << u"\n"_s;
    }
    if (!preview.leftOut.isEmpty()) {
        out() << i18n("It does not get:") << u"\n  "_s << preview.leftOut.join(u"\n  "_s) << u"\n"_s;
    }
    if (preview.hasTpm) {
        out() << VmCopy::tpmText() << u"\n"_s;
    }
    out().flush();
    const Result<QString> folder = VmCopy::clone(*vm, *request, terminalProgress(i18n("Copying")));
    if (!folder) {
        return reportError(folder.error());
    }
    out() << i18n("Made the virtual machine %1 from %2, in %3", request->name, name, *folder) << u"\n"_s;
    out().flush();
    return Exit::Success;
}

} // namespace

QList<CommandSpec> templateCommands()
{
    return {
        CommandSpec{
            {u"template"_s, u"make"_s},
            u"<vm>"_s,
            1,
            1,
            i18n("Make a template of a virtual machine that is off. It cannot be started or changed then."),
            {OptionSpec{u"sysprep"_s, {}, i18n("For a running Microsoft Windows with the QEMU guest agent: run sysprep in it first, which turns it off.")},
             yesOption()},
            runMake},
        CommandSpec{{u"template"_s, u"undo"_s}, u"<template>"_s, 1, 1, i18n("Turn a template back into a virtual machine."), {}, runUndo},
        CommandSpec{{u"template"_s, u"new"_s},
                    u"<template> <name>"_s,
                    2,
                    2,
                    i18n("Make a virtual machine from a template. It keeps only what differs from the template, which then cannot be deleted."),
                    {
                        OptionSpec{u"full"_s, {}, i18n("Copy the disks completely, so that the template is not needed any more.")},
                        OptionSpec{u"sockets"_s, u"number"_s, i18n("Number of processor sockets (this and the next options: default as in the template).")},
                        OptionSpec{u"cores"_s, u"number"_s, i18n("Number of cores for each socket.")},
                        OptionSpec{u"memory"_s, u"size"_s, i18n("Memory, such as 4G.")},
                        OptionSpec{u"nic"_s, u"type"_s, i18n("Connection of the first network card: passt for NAT, bridge, internal or none.")},
                        OptionSpec{u"bridge"_s, u"name"_s, i18n("Connect the first network card to this bridge of the computer.")},
                        OptionSpec{u"network"_s, u"name"_s, i18n("Connect the first network card to the internal network with this name.")},
                        OptionSpec{u"vlan"_s, u"number"_s, i18n("With --network: the VLAN of the card.")},
                        OptionSpec{u"location"_s, u"folder"_s, i18n("VM location to create it in (default: that of the template).")},
                        yesOption(),
                    },
                    runNew},
    };
}

} // namespace PlasmaVm::Cli
