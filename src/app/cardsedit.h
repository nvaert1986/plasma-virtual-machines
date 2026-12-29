// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "host/hostcards.h"

#include <QSet>
#include <QWidget>

#include <functional>

class QLabel;
class QMenu;
class QPushButton;
class QSpinBox;
class QTreeWidget;

namespace PlasmaVm
{

/// The PCI cards of this computer that a VM gets while it runs (CARD-1, CARD-11).
class CardsEdit : public QWidget
{
    Q_OBJECT

public:
    explicit CardsEdit(QWidget *parent = nullptr);

    /// @p newMac gives an address that no other network card has, for a part of a network card (CARD-13).
    void show(const VmConfig &config, std::function<QString()> newMac);
    /// Takes away and adds what the user chose. Fails when there is no place for a card.
    [[nodiscard]] Status apply(VmConfig &config) const;

protected:
    void showEvent(QShowEvent *event) override;

private:
    void lookAgain();
    void refresh();
    void showSelected();
    void fillMenu();
    void ask(const HostCards::Card &card, bool part);
    void add(const HostCards::Card &card, bool part);
    void remove();
    [[nodiscard]] qsizetype selected() const;
    [[nodiscard]] const HostCards::Card *present(const CardConfig &wanted) const;

    /// New ones have no identifier yet.
    QList<CardConfig> m_cards;
    QList<HostCards::Card> m_present;
    std::function<QString()> m_newMac;
    QLabel *m_missing;
    QTreeWidget *m_list;
    QPushButton *m_add;
    QMenu *m_menu;
    QPushButton *m_remove;
    QLabel *m_partsLabel;
    QSpinBox *m_parts;
};

} // namespace PlasmaVm
