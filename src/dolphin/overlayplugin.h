// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "vmquery.h"

#include <KOverlayIconPlugin>

#include <QElapsedTimer>
#include <QFileSystemWatcher>
#include <QSet>
#include <QTimer>

#include <memory>

namespace PlasmaVm
{

/// What gets a mark, for all windows of Dolphin together. It asks again when something changes (DOL-17).
class Marks : public QObject
{
    Q_OBJECT

public:
    Marks();

    /// Asks for the first time when needed.
    [[nodiscard]] bool isMarked(const QString &path);

Q_SIGNALS:
    void changed(const QString &path, bool marked);

private:
    void ask();
    void askSoon();
    void take(const Query::Images &images);

    QSet<QString> m_marked;
    QFileSystemWatcher m_watcher;
    QTimer m_soon;
    QElapsedTimer m_lastAsked;
    bool m_asking = false;
    bool m_askAgain = false;
};

/// The mark on disk images and folders of virtual machines (DOL-16 to DOL-19).
class OverlayPlugin : public KOverlayIconPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "io.github.nvaert1986.plasmavirtualmachines.overlay" FILE "overlayplugin.json")

public:
    explicit OverlayPlugin(QObject *parent = nullptr);

    QStringList getOverlays(const QUrl &item) override;

private:
    std::shared_ptr<Marks> m_marks;
};

} // namespace PlasmaVm
