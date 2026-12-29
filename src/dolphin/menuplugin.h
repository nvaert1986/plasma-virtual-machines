// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <KAbstractFileItemActionPlugin>

#include <QVariantList>

namespace PlasmaVm
{

/// The submenu "Virtual Machines" for files and folders (DOL-1 to DOL-11).
class MenuPlugin : public KAbstractFileItemActionPlugin
{
    Q_OBJECT

public:
    explicit MenuPlugin(QObject *parent, const QVariantList &arguments = {});

    QList<QAction *> actions(const KFileItemListProperties &items, QWidget *window) override;
};

} // namespace PlasmaVm
