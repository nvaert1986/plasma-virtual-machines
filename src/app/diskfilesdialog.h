// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "manage/diskfiles.h"

#include <QDialog>
#include <QList>
#include <QString>

class QPushButton;
class QTreeWidget;

namespace PlasmaVm
{

class WrappedLabel;

/// Shows how much space the disk images of a VM take, and makes them smaller or moves them (USE-1 to USE-3).
class DiskFilesDialog : public QDialog
{
    Q_OBJECT

public:
    struct Row {
        QString id;
        DiskFiles::Usage usage;
    };
    /// @p result tells what happened just before, or is empty.
    DiskFilesDialog(const QString &vmName, const QList<Row> &rows, const QString &result, QWidget *parent = nullptr);

Q_SIGNALS:
    void compactWanted(const QString &diskId);
    void moveWanted(const QString &diskId, const QString &folder);

private:
    void update();
    void chooseFolder();
    [[nodiscard]] const Row *current() const;

    QList<Row> m_rows;
    QTreeWidget *m_list;
    WrappedLabel *m_note;
    QPushButton *m_compact;
    QPushButton *m_move;
};

} // namespace PlasmaVm
