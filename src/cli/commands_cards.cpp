// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Commands for the PCI cards of this computer that a VM can have (CARD-18).

#include "common.h"

#include "config/allocator.h"
#include "host/hostcards.h"

#include <KLocalizedString>

#include <QJsonArray>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Cli
{

namespace
{

constexpr int UsualParts = 4;

int runCardList(const Parsed &parsed)
{
    const HostUse::Source source = HostUse::thisComputer();
    const QList<HostCards::Card> cards = HostCards::read(source);
    const std::optional<HostCards::Missing> missing = HostCards::missing(source);
    if (parsed.json()) {
        QJsonArray array;
        for (const HostCards::Card &card : cards) {
            QJsonArray functions;
            for (const int function : card.functions) {
                functions.append(function);
            }
            array.append(QJsonObject{
                {u"address"_s, card.address},
                {u"vendor"_s, card.vendorId},
                {u"product"_s, card.productId},
                {u"name"_s, card.name},
                {u"kind"_s, card.kind},
                {u"functions"_s, functions},
                {u"drivers"_s, QJsonArray::fromStringList(card.drivers)},
                {u"problem"_s, card.problem},
                {u"maxParts"_s, card.maxParts},
                {u"parts"_s, card.parts},
                {u"freeParts"_s, card.freeParts},
                {u"partProblem"_s, card.partProblem},
            });
        }
        printJson(QJsonObject{{u"cards"_s, array}, {u"missing"_s, missing ? missing->text : QString()}});
        return Exit::Success;
    }
    QList<QStringList> rows{{i18nc("column", "PLACE"),
                             i18nc("column", "DRIVER"),
                             i18nc("column: whether a card can go to a VM", "POSSIBLE"),
                             i18nc("column: parts of a card", "PARTS"),
                             i18nc("column", "NAME")}};
    for (const HostCards::Card &card : cards) {
        const QString parts = card.maxParts == 0 ? u"-"_s : i18nc("the parts of a card there are, and how many there can be", "%1 of %2", card.parts, card.maxParts);
        rows.append({HostCards::shortAddress(card.address),
                     card.drivers.isEmpty() ? u"-"_s : card.drivers.join(u',') ,
                     card.problem.isEmpty() ? i18nc("a card can go to a VM", "yes") : i18nc("a card cannot go to a VM", "no"),
                     parts,
                     card.name});
    }
    printTable(rows);
    for (const HostCards::Card &card : cards) {
        if (!card.problem.isEmpty()) {
            out() << HostCards::shortAddress(card.address) << u": "_s << card.problem << u"\n"_s;
        }
    }
    if (missing) {
        out() << missing->text << u"\n"_s << missing->advice << u"\n"_s;
    }
    out().flush();
    return Exit::Success;
}

int runCardShow(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    QJsonArray array;
    QList<QStringList> rows{{i18nc("column", "ID"), i18nc("column", "PLACE"), i18nc("column: a whole card or a part of it", "WHAT"), i18nc("column", "NAME")}};
    for (const CardConfig &card : target->config.cards) {
        array.append(QJsonObject{{u"id"_s, card.id}, {u"address"_s, card.address}, {u"part"_s, card.part}, {u"name"_s, card.name}, {u"mac"_s, card.mac}});
        rows.append({card.id,
                     HostCards::shortAddress(card.address),
                     card.part ? i18nc("what a virtual machine gets of a card", "a part") : i18nc("what a virtual machine gets of a card", "whole"),
                     card.name});
    }
    if (parsed.json()) {
        printJson(QJsonObject{{u"cards"_s, array}});
    } else {
        printTable(rows);
    }
    return Exit::Success;
}

int runCardAdd(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const Result<HostCards::Card> card = HostCards::find(HostCards::read(HostUse::thisComputer()), parsed.positional.at(1));
    if (!card) {
        return reportError(card.error());
    }
    const bool part = parsed.isSet(u"part"_s) || parsed.isSet(u"parts"_s);
    int parts = std::min(UsualParts, std::max(card->maxParts, 1));
    if (parsed.isSet(u"parts"_s)) {
        bool isNumber = false;
        parts = parsed.value(u"parts"_s).toInt(&isNumber);
        if (!isNumber || parts < 1 || parts > card->maxParts) {
            return reportError(Error{ErrorCode::Usage, i18n("The card can have between 1 and %1 parts.", card->maxParts), {}});
        }
    }
    const CardConfig chosen = HostCards::choice(*card, part, parts, part && card->isNetwork ? Allocator::generateMac(target->world.macs()) : QString());
    if (const Status usable = HostCards::check(chosen, {*card}); !usable) {
        return reportError(usable.error());
    }
    if (const int answer = confirm(parsed, i18n("%1 Do you want that?", HostCards::warning(*card, part))); answer != Exit::Success) {
        return answer;
    }
    if (const Status added = Allocator::addCard(target->config, chosen); !added) {
        return reportError(added.error());
    }
    return saveAndReport(*target,
                         target->config,
                         i18n("The virtual machine gets %1 at every start, as %2.", HostCards::title(chosen), target->config.cards.constLast().id));
}

int runCardRemove(const Parsed &parsed)
{
    Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QString id = parsed.positional.at(1);
    const auto found = std::ranges::find(target->config.cards, id, &CardConfig::id);
    if (found == target->config.cards.end()) {
        return reportError(Error{ErrorCode::NotFound, i18n("%1 has no card \"%2\". See: plasma-vm card show %1", target->config.name, id), {}});
    }
    target->config.cards.erase(found);
    return saveAndReport(*target, target->config, i18n("Removed %1.", id));
}

} // namespace

QList<CommandSpec> cardCommands()
{
    return {
        CommandSpec{{u"card"_s, u"list"_s}, {}, 0, 0, i18n("List the PCI cards of this computer, and which of them a virtual machine can have."), {jsonOption()}, runCardList},
        CommandSpec{{u"card"_s, u"show"_s}, u"<vm>"_s, 1, 1, i18n("List the cards of this computer that a virtual machine has."), {jsonOption()}, runCardShow},
        CommandSpec{{u"card"_s, u"add"_s},
                    u"<vm> <place>"_s,
                    2,
                    2,
                    i18n("Give a virtual machine a PCI card of this computer while it runs. The place is one from the list, such as 01:00.0."),
                    {OptionSpec{u"part"_s, {}, i18n("Give it a part of the card, when the card can be divided (SR-IOV).")},
                     OptionSpec{u"parts"_s, u"number"_s, i18n("The same, and divide the card into so many parts when it is not divided yet.")},
                     yesOption()},
                    runCardAdd},
        CommandSpec{{u"card"_s, u"remove"_s}, u"<vm> <id>"_s, 2, 2, i18n("Take a card out of the settings of a virtual machine."), {}, runCardRemove},
    };
}

} // namespace PlasmaVm::Cli
