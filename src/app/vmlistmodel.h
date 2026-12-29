// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "lifecycle/vmmonitor.h"

#include <QAbstractItemModel>
#include <QHash>
#include <QString>

namespace PlasmaVm
{

/// The state of a VM in words, such as "Running".
[[nodiscard]] QString stateText(const VmEntry &entry);
/// Name of an icon for the state of a VM.
[[nodiscard]] QString stateIcon(const VmEntry &entry);
/// The name of a VM; the folder name when its configuration cannot be read.
[[nodiscard]] QString displayName(const VmEntry &entry);
[[nodiscard]] bool isTemplate(const VmEntry &entry);
/// What is wrong with a VM that cannot be used, or nothing (WIN-2).
[[nodiscard]] QString problemText(const VmEntry &entry);

/// The groups with their VMs, the VMs without a group, and the locations that cannot be read.
class VmListModel : public QAbstractItemModel
{
    Q_OBJECT

public:
    enum Role {
        /// Identifies a row across changes: the VM folder, the location, or groupPath().
        PathRole = Qt::UserRole,
        /// True for a location that cannot be read.
        IsLocationRole,
    };

    struct Group {
        QString name;
        /// Places in the list of VMs.
        QList<qsizetype> members;

        friend bool operator==(const Group &, const Group &) = default;
    };
    /// What PathRole says for a group. No folder has such a name, because it does not begin with a slash.
    [[nodiscard]] static QString groupPath(const QString &name);

    explicit VmListModel(QObject *parent = nullptr);

    void setSnapshot(const VmSnapshot &snapshot);
    /// Shows @p text instead of the state while an operation runs; empty to end that.
    void setBusy(const QString &folder, const QString &text);

    /// Names of operating systems by identifier. Until they are known the identifier is shown.
    void setSystemNames(const QHash<QString, QString> &names);
    [[nodiscard]] QString systemName(const QString &id) const;

    [[nodiscard]] QModelIndex indexOf(const QString &path) const;
    [[nodiscard]] const VmEntry *entryAt(const QModelIndex &index) const;
    [[nodiscard]] const LocationProblem *locationAt(const QModelIndex &index) const;

    [[nodiscard]] const Group *groupAt(const QModelIndex &index) const;
    [[nodiscard]] const QList<Group> &groups() const
    {
        return m_groups;
    }
    [[nodiscard]] QList<const VmEntry *> membersOf(const Group &group) const;

    using QAbstractItemModel::parent;
    [[nodiscard]] QModelIndex index(int row, int column, const QModelIndex &parent = {}) const override;
    [[nodiscard]] QModelIndex parent(const QModelIndex &index) const override;
    [[nodiscard]] int columnCount(const QModelIndex &parent = {}) const override;
    [[nodiscard]] int rowCount(const QModelIndex &parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex &index, int role) const override;

private:
    /// What decides about the rows; a change of it is a new list.
    [[nodiscard]] QStringList layoutKey() const;
    void tellAllChanged(const QList<int> &roles);
    [[nodiscard]] QVariant groupData(const Group &group, int role) const;

    QList<VmEntry> m_entries;
    QList<Group> m_groups;
    /// The VMs without a group, as places in the list of VMs.
    QList<qsizetype> m_loose;
    QList<LocationProblem> m_locations;
    QHash<QString, QString> m_busy;
    QHash<QString, QString> m_systemNames;
};

} // namespace PlasmaVm
