// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "lifecycle/vmmonitor.h"
#include "snapshot/snapshots.h"

#include <QDialog>
#include <QWidget>

#include <functional>

class KMessageWidget;
class QCheckBox;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTreeWidget;

namespace PlasmaVm
{

/// Asks for the name and the description of a snapshot, and whether the running state belongs to it.
class SnapshotDialog : public QDialog
{
    Q_OBJECT

public:
    /// For a new snapshot of @p vm. What is possible is looked up while the dialog is open.
    SnapshotDialog(const KnownVm &vm, SnapshotIndex index, QWidget *parent);
    /// For the texts of @p snapshot.
    SnapshotDialog(const Snapshot &snapshot, SnapshotIndex index, QWidget *parent);

    [[nodiscard]] Snapshots::Request request() const;

private:
    void build();
    void showAbility(const Snapshots::Ability &ability);
    void check();

    SnapshotIndex m_index;
    /// The snapshot that is changed; empty for a new one.
    QString m_id;
    QString m_obstacle;
    QLineEdit *m_name = nullptr;
    QPlainTextEdit *m_description = nullptr;
    QCheckBox *m_state = nullptr;
    QLabel *m_note = nullptr;
    KMessageWidget *m_message = nullptr;
    QDialogButtonBox *m_buttons = nullptr;
};

/// The snapshots of the selected VM (SNAP-12).
class SnapshotsTab : public QWidget
{
    Q_OBJECT

public:
    /// Works on the VM and gives what the user should know. Not for the user interface thread.
    using Work = std::function<Result<QStringList>()>;

    explicit SnapshotsTab(QWidget *parent = nullptr);

    /// @p entry may be null. @p idle is false while something else is done with the VM.
    void setVm(const VmEntry *entry, bool idle);
    /// Reads the snapshots again.
    void reload();
    void showNotes(const QStringList &notes);

Q_SIGNALS:
    void requested(const QString &folder, const QString &busyText, const PlasmaVm::SnapshotsTab::Work &work);

private:
    void showIndex(const Result<SnapshotIndex> &index);
    void showDetails();
    void updateButtons();
    void take();
    void restore();
    void restoreNow(const KnownVm &vm, const QString &id, const Snapshots::RestoreOptions &options);
    void edit();
    void remove();
    /// The selected snapshot, or null for the present state.
    [[nodiscard]] const Snapshot *selected() const;

    KnownVm m_vm;
    bool m_active = false;
    bool m_idle = false;
    bool m_readable = false;
    /// Counts what was asked for, so that a late answer about another VM is not shown.
    int m_request = 0;
    SnapshotIndex m_index;
    KMessageWidget *m_message;
    QTreeWidget *m_tree;
    QLabel *m_picture;
    QLabel *m_title;
    QLabel *m_details;
    QPushButton *m_take;
    QPushButton *m_restore;
    QPushButton *m_edit;
    QPushButton *m_delete;
};

} // namespace PlasmaVm
