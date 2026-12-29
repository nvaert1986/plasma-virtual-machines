// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "formgroups.h"

#include <KSeparator>

#include <QFormLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>

namespace PlasmaVm::FormGroups
{

void add(QFormLayout *form, const QString &iconName, const QString &title)
{
    auto *heading = new QWidget(form->parentWidget());
    auto *row = new QHBoxLayout(heading);
    row->setContentsMargins(0, form->rowCount() == 0 ? 0 : 10, 0, 2);
    auto *icon = new QLabel(heading);
    icon->setPixmap(QIcon::fromTheme(iconName).pixmap(22, 22));
    auto *text = new QLabel(title, heading);
    QFont bold = text->font();
    bold.setBold(true);
    text->setFont(bold);
    row->addWidget(icon);
    row->addWidget(text);
    row->addWidget(new KSeparator(Qt::Horizontal, heading), 1);
    form->addRow(heading);
}

} // namespace PlasmaVm::FormGroups
