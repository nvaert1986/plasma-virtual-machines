// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "cardsedit.h"

#include "config/allocator.h"
#include "messages.h"

#include <KLocalizedString>

#include <QFormLayout>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

QIcon cardIcon()
{
    return QIcon::fromTheme(u"audio-card"_s);
}

/// How many parts are made when the user says nothing else (choice E4 of spec 016).
constexpr int UsualParts = 4;

} // namespace

CardsEdit::CardsEdit(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    auto *text = new QLabel(i18n("The virtual machine gets these PCI cards while it runs, and uses them with its own drivers. This computer has them back "
                                 "afterwards. An administrator gives the password at each start. This is experimental: it was not tested with real cards yet."),
                            this);
    text->setWordWrap(true);
    layout->addWidget(text);
    m_missing = new QLabel(this);
    m_missing->setObjectName("cardsmissing"_L1);
    m_missing->setWordWrap(true);
    m_missing->setTextFormat(Qt::PlainText);
    layout->addWidget(m_missing);
    auto *row = new QHBoxLayout;
    layout->addLayout(row, 1);
    m_list = new QTreeWidget(this);
    m_list->setObjectName("cards"_L1);
    m_list->setAccessibleName(i18nc("@title", "Cards"));
    m_list->setRootIsDecorated(false);
    m_list->setHeaderLabels({i18nc("@title:column", "Card"), i18nc("@title:column a whole card or a part of it", "What"), i18nc("@title:column", "Now")});
    row->addWidget(m_list, 1);
    auto *buttons = new QVBoxLayout;
    row->addLayout(buttons);
    m_add = new QPushButton(QIcon::fromTheme(u"list-add"_s), i18nc("@action:button", "Add"), this);
    m_add->setObjectName("addcard"_L1);
    m_menu = new QMenu(m_add);
    m_menu->setToolTipsVisible(true);
    m_add->setMenu(m_menu);
    m_remove = new QPushButton(QIcon::fromTheme(u"list-remove"_s), i18nc("@action:button", "Remove"), this);
    m_remove->setObjectName("removecard"_L1);
    buttons->addWidget(m_add);
    buttons->addWidget(m_remove);
    buttons->addStretch();
    auto *form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);
    form->setFormAlignment(Qt::AlignLeft);
    layout->addLayout(form);
    m_parts = new QSpinBox(this);
    m_parts->setObjectName("cardparts"_L1);
    m_parts->setMinimum(1);
    m_parts->setToolTip(
        i18nc("@info:tooltip", "Into how many parts the card is divided at the start, when it is not divided yet. Each virtual machine gets one."));
    m_partsLabel = new QLabel(i18nc("@label:spinbox", "Number of parts:"), this);
    m_partsLabel->setBuddy(m_parts);
    form->addRow(m_partsLabel, m_parts);
    connect(m_menu, &QMenu::aboutToShow, this, &CardsEdit::fillMenu);
    connect(m_list, &QTreeWidget::itemSelectionChanged, this, &CardsEdit::showSelected);
    connect(m_remove, &QPushButton::clicked, this, &CardsEdit::remove);
    connect(m_parts, &QSpinBox::valueChanged, this, [this](int parts) {
        if (const qsizetype chosen = selected(); chosen >= 0 && m_cards.at(chosen).part) {
            m_cards[chosen].makeParts = parts;
        }
    });
}

void CardsEdit::show(const VmConfig &config, std::function<QString()> newMac)
{
    m_cards = config.cards;
    m_newMac = std::move(newMac);
    refresh();
}

Status CardsEdit::apply(VmConfig &config) const
{
    config.cards.removeIf([this](const CardConfig &card) {
        return !std::ranges::contains(m_cards, card.id, &CardConfig::id);
    });
    for (const CardConfig &card : m_cards) {
        const auto there = std::ranges::find(config.cards, card.id, &CardConfig::id);
        if (!card.id.isEmpty() && there != config.cards.end()) {
            there->makeParts = card.makeParts;
        } else if (const Status added = Allocator::addCard(config, card); !added) {
            return added;
        }
    }
    return {};
}

void CardsEdit::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    lookAgain();
}

void CardsEdit::lookAgain()
{
    const HostUse::Source source = HostUse::thisComputer();
    m_present = HostCards::read(source);
    const std::optional<HostCards::Missing> missing = HostCards::missing(source);
    m_missing->setVisible(missing.has_value());
    m_missing->setText(missing ? missing->text + u' ' + missing->advice : QString());
    refresh();
}

const HostCards::Card *CardsEdit::present(const CardConfig &wanted) const
{
    const auto found = std::ranges::find_if(m_present, [&wanted](const HostCards::Card &card) {
        return card.address == wanted.address && card.vendorId == wanted.vendorId && card.productId == wanted.productId;
    });
    return found == m_present.end() ? nullptr : &*found;
}

qsizetype CardsEdit::selected() const
{
    return m_list->indexOfTopLevelItem(m_list->currentItem());
}

void CardsEdit::refresh()
{
    const qsizetype row = std::clamp<qsizetype>(selected(), 0, std::max<qsizetype>(m_cards.size() - 1, 0));
    {
        const QSignalBlocker blocker(m_list);
        m_list->clear();
        for (qsizetype i = 0; i < m_cards.size(); ++i) {
            const CardConfig &wanted = m_cards.at(i);
            const HostCards::Card *card = present(wanted);
            const QString what =
                wanted.part ? i18nc("what a virtual machine gets of a card", "A part") : i18nc("what a virtual machine gets of a card", "The whole card");
            const QString problem = card == nullptr ? QString() : wanted.part ? card->partProblem : card->problem;
            const QString now = card == nullptr ? i18nc("a PCI card", "Not in this computer")
                : problem.isEmpty()             ? i18nc("a PCI card that a virtual machine can have", "Available")
                                                : i18nc("a PCI card that a virtual machine cannot have now", "Not possible");
            auto *item = new QTreeWidgetItem(m_list, {HostCards::title(wanted), what, now});
            item->setIcon(0, cardIcon());
            item->setToolTip(0, HostCards::title(wanted));
            item->setToolTip(2, Messages::asRichText(problem));
            if (i == row) {
                m_list->setCurrentItem(item);
            }
        }
        for (int column = 0; column < 2; ++column) {
            m_list->resizeColumnToContents(column);
        }
        // The names are long, and the other columns have to be visible too.
        m_list->setColumnWidth(0, std::min(m_list->columnWidth(0), 360));
    }
    showSelected();
}

void CardsEdit::showSelected()
{
    const QSignalBlocker blocker(m_parts);
    const qsizetype row = selected();
    m_remove->setEnabled(row >= 0);
    const bool part = row >= 0 && m_cards.at(row).part;
    m_partsLabel->setEnabled(part);
    m_parts->setEnabled(part);
    if (!part) {
        return;
    }
    const HostCards::Card *card = present(m_cards.at(row));
    m_parts->setMaximum(card == nullptr ? Limits::MaxCardParts : std::clamp(card->maxParts, 1, Limits::MaxCardParts));
    m_parts->setValue(m_cards.at(row).makeParts);
}

void CardsEdit::fillMenu()
{
    lookAgain();
    m_menu->clear();
    const auto addAction = [this](const HostCards::Card &card, bool part) {
        const QString name = part ? i18nc("@action:inmenu", "A part of %1", HostCards::title(card)) : HostCards::title(card);
        // An ampersand in a name is no shortcut.
        QAction *action = m_menu->addAction(cardIcon(), QString(name).replace(u'&', u"&&"_s));
        const QString problem = part ? card.partProblem : card.problem;
        action->setData(card.address);
        action->setEnabled(problem.isEmpty());
        action->setToolTip(Messages::asRichText(problem.isEmpty() ? card.kind : problem));
        connect(action, &QAction::triggered, this, [this, card, part] {
            ask(card, part);
        });
    };
    for (const HostCards::Card &card : std::as_const(m_present)) {
        const bool chosen = std::ranges::any_of(m_cards, [&card](const CardConfig &wanted) {
            return wanted.address == card.address && !wanted.part;
        });
        if (chosen) {
            continue;
        }
        if (!std::ranges::contains(m_cards, card.address, &CardConfig::address)) {
            addAction(card, false);
        }
        if (card.maxParts > 0) {
            addAction(card, true);
        }
    }
    if (m_menu->isEmpty()) {
        m_menu->addAction(i18nc("@action:inmenu", "This computer has no other cards"))->setEnabled(false);
    }
}

void CardsEdit::ask(const HostCards::Card &card, bool part)
{
    Messages::askDangerous(this,
                           i18nc("@title:window", "Add a Card"),
                           HostCards::warning(card, part),
                           i18nc("@action:button", "Add"),
                           u"list-add"_s,
                           [this, card, part] {
                               add(card, part);
                           });
}

void CardsEdit::add(const HostCards::Card &card, bool part)
{
    m_cards.append(HostCards::choice(card, part, UsualParts, part && card.isNetwork && m_newMac ? m_newMac() : QString()));
    refresh();
    m_list->setCurrentItem(m_list->topLevelItem(m_list->topLevelItemCount() - 1));
}

void CardsEdit::remove()
{
    if (const qsizetype row = selected(); row >= 0) {
        m_cards.removeAt(row);
        refresh();
    }
}

} // namespace PlasmaVm
