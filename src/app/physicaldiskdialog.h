// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "host/physicaldisks.h"

#include <QDialog>

class KMessageWidget;
class QCheckBox;
class QDialogButtonBox;
class QTreeWidget;

namespace PlasmaVm
{

/// Chooses a whole disk of this computer for a VM (PHY-1, PHY-3, PHY-7).
class PhysicalDiskDialog : public QDialog
{
    Q_OBJECT

public:
    explicit PhysicalDiskDialog(const QList<PhysicalDisks::Disk> &disks, QWidget *parent = nullptr);

Q_SIGNALS:
    void chosen(const PlasmaVm::PhysicalDisks::Disk &disk, bool readOnly);

private:
    void showSelected();
    [[nodiscard]] const PhysicalDisks::Disk *selected() const;

    QList<PhysicalDisks::Disk> m_disks;
    QTreeWidget *m_list;
    QCheckBox *m_readOnly;
    KMessageWidget *m_consequence;
    QDialogButtonBox *m_buttons;
};

} // namespace PlasmaVm
