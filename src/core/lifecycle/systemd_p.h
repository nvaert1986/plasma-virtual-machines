// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// Private types of the systemd D-Bus access. Not for use outside lifecycle/systemd.cpp;
// they are in a header only because the meta-object compiler needs to see them.

#include <QDBusArgument>
#include <QDBusObjectPath>
#include <QDBusVariant>
#include <QHash>
#include <QList>
#include <QMetaType>
#include <QObject>
#include <QString>
#include <QStringList>

namespace PlasmaVm
{

/// `(sv)`: one unit property.
struct SystemdProperty {
    QString name;
    QDBusVariant value;
};

/// `(sasb)`: one command of an Exec* property.
struct SystemdExecCommand {
    QString path;
    QStringList arguments;
    bool ignoreFailure = false;
};

/// `(sa(sv))`: an auxiliary unit of StartTransientUnit (always empty here).
struct SystemdAuxUnit {
    QString name;
    QList<SystemdProperty> properties;
};

/// `(ssssssouso)`: one entry of ListUnits.
struct SystemdUnitListEntry {
    QString name;
    QString description;
    QString loadState;
    QString activeState;
    QString subState;
    QString following;
    QDBusObjectPath path;
    uint jobId = 0;
    QString jobType;
    QDBusObjectPath jobPath;
};

/// `(ssbt)`: a place that a unit sees; it may be absent when `ignoreAbsent`.
struct BindPath {
    QString source;
    QString destination;
    bool ignoreAbsent = false;
    qulonglong flags = 0;
};
using BindPaths = QList<BindPath>;

/// `(ss)`: an empty folder in place of what is there, and its mount options.
struct TemporaryFolder {
    QString path;
    QString options;
};
using TemporaryFolders = QList<TemporaryFolder>;

/// `(bas)`: only these, or all but these.
struct SystemdFilter {
    bool isAllowList = true;
    QStringList names;
};

QDBusArgument &operator<<(QDBusArgument &argument, const BindPath &path);
const QDBusArgument &operator>>(const QDBusArgument &argument, BindPath &path);
QDBusArgument &operator<<(QDBusArgument &argument, const TemporaryFolder &folder);
const QDBusArgument &operator>>(const QDBusArgument &argument, TemporaryFolder &folder);
QDBusArgument &operator<<(QDBusArgument &argument, const SystemdFilter &filter);
const QDBusArgument &operator>>(const QDBusArgument &argument, SystemdFilter &filter);
QDBusArgument &operator<<(QDBusArgument &argument, const SystemdProperty &property);
const QDBusArgument &operator>>(const QDBusArgument &argument, SystemdProperty &property);
QDBusArgument &operator<<(QDBusArgument &argument, const SystemdExecCommand &command);
const QDBusArgument &operator>>(const QDBusArgument &argument, SystemdExecCommand &command);
QDBusArgument &operator<<(QDBusArgument &argument, const SystemdAuxUnit &unit);
const QDBusArgument &operator>>(const QDBusArgument &argument, SystemdAuxUnit &unit);
QDBusArgument &operator<<(QDBusArgument &argument, const SystemdUnitListEntry &entry);
const QDBusArgument &operator>>(const QDBusArgument &argument, SystemdUnitListEntry &entry);

/// Collects the results of finished jobs from the manager's JobRemoved signal.
class SystemdJobWatcher : public QObject
{
    Q_OBJECT

public:
    [[nodiscard]] const QHash<QString, QString> &results() const
    {
        return m_results;
    }

public Q_SLOTS:
    void onJobRemoved(uint id, const QDBusObjectPath &job, const QString &unit, const QString &result);

Q_SIGNALS:
    void jobFinished();

private:
    QHash<QString, QString> m_results;
};

} // namespace PlasmaVm

Q_DECLARE_METATYPE(PlasmaVm::SystemdProperty)
Q_DECLARE_METATYPE(PlasmaVm::SystemdExecCommand)
Q_DECLARE_METATYPE(PlasmaVm::SystemdAuxUnit)
Q_DECLARE_METATYPE(PlasmaVm::SystemdUnitListEntry)
Q_DECLARE_METATYPE(PlasmaVm::BindPath)
Q_DECLARE_METATYPE(PlasmaVm::TemporaryFolder)
Q_DECLARE_METATYPE(PlasmaVm::SystemdFilter)
