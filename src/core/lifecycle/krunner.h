// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QDBusArgument>
#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantMap>

#include <functional>

namespace PlasmaVm
{

/// Something else than opening that KRunner offers for a match. On the bus: (sss).
struct RunnerAction {
    QString id;
    QString text;
    QString icon;
};
using RunnerActions = QList<RunnerAction>;

/// A line in KRunner. On the bus: (sssida{sv}).
struct RunnerMatch {
    QString id;
    QString text;
    QString icon;
    int category = 0;
    double relevance = 0;
    QVariantMap properties;
};
using RunnerMatches = QList<RunnerMatch>;

QDBusArgument &operator<<(QDBusArgument &argument, const RunnerAction &action);
const QDBusArgument &operator>>(const QDBusArgument &argument, RunnerAction &action);
QDBusArgument &operator<<(QDBusArgument &argument, const RunnerMatch &match);
const QDBusArgument &operator>>(const QDBusArgument &argument, RunnerMatch &match);

/// Answers KRunner over D-Bus (KRU-1, KRU-2). The bus starts it when KRunner asks, and it ends by itself.
class Runner : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.krunner1")

public:
    static constexpr QLatin1StringView ServiceName{"io.github.nvaert1986.plasmavirtualmachines.runner"};
    static constexpr int MaxMatches = 10;
    static constexpr qsizetype MaxQuery = 200;

    /// Starts the application with these arguments. The token lets its window come to the front.
    using Open = std::function<Status(const QStringList &arguments, const QString &token)>;

    explicit Runner(Open open, QObject *parent = nullptr);

    /// What the service runs. Returns the process exit code.
    [[nodiscard]] static int serve();

public Q_SLOTS:
    PlasmaVm::RunnerActions Actions();
    PlasmaVm::RunnerMatches Match(const QString &query);
    void SetActivationToken(const QString &token);
    void Run(const QString &id, const QString &action);
    void Teardown();

Q_SIGNALS:
    /// Not on the bus: nobody asked for a while.
    void idle();

private:
    Open m_open;
    QString m_token;
    QTimer m_idle;
};

} // namespace PlasmaVm

Q_DECLARE_METATYPE(PlasmaVm::RunnerAction)
Q_DECLARE_METATYPE(PlasmaVm::RunnerMatch)
