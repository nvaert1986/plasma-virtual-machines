// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "registry/groups.h"
#include "registry/registry.h"

#include <QDialog>
#include <QList>

class QPushButton;
class QTableWidget;

namespace PlasmaVm
{

/// The order in which the VMs of a group start, and the wait after each of them (ORD-1).
class GroupOrderDialog : public QDialog
{
    Q_OBJECT

public:
    /// @p members in their present order.
    GroupOrderDialog(const QString &group, const QList<KnownVm> &members, const Groups &groups, QWidget *parent);

    /// Writes what was chosen into @p groups.
    [[nodiscard]] Status apply(Groups &groups) const;

private:
    struct Row {
        QUuid vm;
        QString name;
        bool hasAgent = false;
        GroupStep step;
    };

    void fill(int selected);
    void move(int by);
    void updateButtons();

    QString m_group;
    QList<Row> m_rows;
    QTableWidget *m_table;
    QPushButton *m_up;
    QPushButton *m_down;
    bool m_forget = false;
};

} // namespace PlasmaVm
