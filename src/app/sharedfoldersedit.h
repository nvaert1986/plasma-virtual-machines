// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;

namespace PlasmaVm
{

/// The folders of this computer that a VM can use (SHR-1, SHR-7).
///
/// A folder takes a place in the VM as other devices do, so whoever has the whole configuration adds and
/// removes it, and then calls setFolders().
class SharedFoldersEdit : public QWidget
{
    Q_OBJECT

public:
    explicit SharedFoldersEdit(QWidget *parent = nullptr);

    void setFolders(const QList<SharedFolderConfig> &folders);
    [[nodiscard]] QList<SharedFolderConfig> folders() const;

    /// Asks what must be asked about the folder and then emits addRequested().
    void chooseFolder(const QString &path);

Q_SIGNALS:
    void addRequested(const QString &path);
    void removeRequested(const QString &id);
    /// Name, access or way of a folder.
    void changed();

private:
    void askFolder();
    void refresh();
    void showSelected();
    void showHelp();
    void applySelected();
    [[nodiscard]] qsizetype selected() const;

    QList<SharedFolderConfig> m_folders;
    QTreeWidget *m_list;
    QPushButton *m_add;
    QPushButton *m_remove;
    QGroupBox *m_box;
    QLineEdit *m_name;
    QCheckBox *m_readOnly;
    QComboBox *m_way;
    QLabel *m_help;
};

} // namespace PlasmaVm
