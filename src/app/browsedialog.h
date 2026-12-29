// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "registry/registry.h"
#include "snapshot/snapshotindex.h"

#include <QDialog>

class QComboBox;

namespace PlasmaVm
{

/// Which disk of a VM to look at, and as it was when (BRW-24).
class BrowseDialog : public QDialog
{
    Q_OBJECT

public:
    BrowseDialog(const VmConfig &config, const SnapshotIndex &snapshots, QWidget *parent = nullptr);

    /// The disks whose files can be shown: not the ones that are a disk of this computer.
    [[nodiscard]] static QList<DiskConfig> disksOf(const VmConfig &config);

    [[nodiscard]] QString disk() const;
    /// Empty for as it is now.
    [[nodiscard]] QString snapshot() const;

private:
    QComboBox *m_disk;
    QComboBox *m_moment;
};

} // namespace PlasmaVm
