// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/hardware.h"

#include <KLocalizedString>

#include <QComboBox>
#include <QSignalBlocker>

#include <algorithm>
#include <optional>

namespace PlasmaVm
{

/// The choice a drop-down list shows, for a list that was filled by fillChoices().
template<typename Choice>
[[nodiscard]] Choice chosen(const QComboBox *list)
{
    return static_cast<Choice>(list->currentData().toInt());
}

/// Fills a drop-down list with the names of @p choices and shows @p current, which is added
/// when it is not one of them. The entry of @p recommended is marked (WIZ-8). No signals.
template<typename Choice>
void fillChoices(QComboBox *list, QList<Choice> choices, Choice current, std::optional<Choice> recommended = {})
{
    if (!choices.contains(current)) {
        choices.append(current);
    }
    const QSignalBlocker blocker(list);
    list->clear();
    for (const Choice choice : std::as_const(choices)) {
        const QString name = Hardware::label(choice);
        list->addItem(recommended == choice ? i18nc("@item:inlistbox %1 is a choice such as SATA", "%1 (recommended)", name) : name, static_cast<int>(choice));
    }
    list->setCurrentIndex(list->findData(static_cast<int>(current)));
}

} // namespace PlasmaVm
