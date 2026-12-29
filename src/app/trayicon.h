// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "lifecycle/vmmonitor.h"

#include <QIcon>
#include <QList>
#include <QMenu>
#include <QObject>
#include <QString>
#include <QTimer>

#include <memory>

class KStatusNotifierItem;

namespace PlasmaVm
{

/// The icon in the system tray, with its menu (TRAY-1, TRAY-4).
///
/// It is not on the desktop until attach() is called, so that tests can use everything else (TST-40).
class TrayIcon : public QObject
{
    Q_OBJECT

public:
    explicit TrayIcon(QObject *parent = nullptr);
    ~TrayIcon() override;

    /// Puts the icon in the tray of the desktop, and follows whether there is one.
    void attach();

    /// Whether the user can see the icon. Without it, a hidden window could not be found again (TRAY-3).
    [[nodiscard]] bool isAvailable() const
    {
        return m_available;
    }
    /// For attach() and for tests.
    void setAvailable(bool available);

    void setEntries(const QList<VmEntry> &entries);
    /// A message beside the icon that goes away by itself.
    void say(const QString &title, const QString &text);

    [[nodiscard]] QMenu *menu() const
    {
        return m_menu.get();
    }
    /// What the pointer shows over the icon.
    [[nodiscard]] QString summary() const
    {
        return m_summary;
    }

    /// The logo, with the number of virtual machines that run.
    [[nodiscard]] static QIcon icon(int running);

Q_SIGNALS:
    void availableChanged(bool available);
    /// The icon was clicked.
    void activated();
    void showRequested();
    void quitRequested();
    void openRequested(const QString &folder);
    void startRequested(const QString &folder);
    void shutDownRequested(const QString &folder);
    void pauseRequested(const QString &folder);
    void resumeRequested(const QString &folder);

private Q_SLOTS:
    /// A slot, because D-Bus calls it by its name.
    void askForHost();

private:
    using FolderSignal = void (TrayIcon::*)(const QString &);

    void rebuildMenu(const QList<VmEntry> &entries);
    void addAction(QMenu *menu, const QString &iconName, const QString &text, const QString &folder, FolderSignal signal);

    std::unique_ptr<QMenu> m_menu;
    KStatusNotifierItem *m_item = nullptr;
    QTimer m_goneTimer;
    bool m_available = false;
    QString m_summary;
    /// What the menu shows, to leave an open menu alone when nothing in it changed.
    QStringList m_shown;
};

} // namespace PlasmaVm
