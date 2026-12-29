// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "screenpreferences.h"

#include <QList>
#include <QToolBar>

#include <functional>

class QActionGroup;
class QLabel;

namespace PlasmaVm
{

/// Keys that the desktop may keep for itself, to be sent from a menu (SCR-5).
struct KeyCombination {
    /// For the name of an action.
    QString name;
    QString text;
    /// Linux key codes.
    QList<uint> codes;
    /// Begins a new part of the menu.
    bool newPart = false;
};
[[nodiscard]] QList<KeyCombination> keyCombinations();

/// The four ways of scaling, as actions of which one is checked. @p chosen gets what the user picks.
[[nodiscard]] QActionGroup *makeScalingActions(QObject *parent, std::function<void(Scaling)> chosen);
/// Checks the action of @p scaling, without calling back.
void showScaling(QActionGroup *actions, Scaling scaling);

/// The ways of sharing the clipboard, in the same manner.
[[nodiscard]] QActionGroup *makeClipboardActions(QObject *parent, std::function<void(ClipboardMode)> chosen);
void showClipboard(QActionGroup *actions, ClipboardMode mode);

/// "Guest Follows the Window" (SCR-27).
[[nodiscard]] QAction *makeFollowAction(QObject *parent);
/// A switch for the sound of a VM (SND-6).
[[nodiscard]] QAction *makeMuteAction(QObject *parent);
void showMuted(QAction *action, bool available, bool muted);

/// The buttons of a screen in a window of its own. In full screen the same bar appears at the top edge
/// (SCR-12).
class ScreenBar : public QToolBar
{
    Q_OBJECT

public:
    /// @p console: 0 for the first screen of the VM.
    explicit ScreenBar(QWidget *parent = nullptr, int console = 0);

    void setName(const QString &name);
    void setRunning(bool running, bool picture);
    void setScaling(Scaling scaling);
    void setShortcutsToGuest(bool on);
    void setClipboard(ClipboardMode mode);
    void setFollowWindow(bool on);
    void setSound(bool available, bool muted);
    void setFullScreen(bool on);
    /// Whether one of its menus is open. It must not disappear then.
    [[nodiscard]] bool isMenuOpen() const;

Q_SIGNALS:
    void combinationChosen(const QList<uint> &codes);
    void typeTextChosen();
    void scalingChosen(PlasmaVm::Scaling scaling);
    void shortcutsToGuestChosen(bool on);
    void clipboardChosen(PlasmaVm::ClipboardMode mode);
    void followWindowChosen(bool on);
    void muteChosen(bool muted);
    void shutDownRequested();
    void fullScreenRequested();
    /// Back to the main window.
    void returnRequested();

private:
    QAction *addMenu(const QString &iconName, const QString &text, QMenu *menu);

    QLabel *m_name;
    QAction *m_keys;
    QActionGroup *m_scaling;
    QAction *m_shortcuts;
    QAction *m_follow;
    QActionGroup *m_clipboard;
    QAction *m_mute;
    QAction *m_shutDown;
    QAction *m_fullScreen;
    QList<QMenu *> m_menus;
};

} // namespace PlasmaVm
