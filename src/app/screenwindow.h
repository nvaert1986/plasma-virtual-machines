// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QTimer>
#include <QUuid>
#include <QWidget>

class QLabel;
class QVBoxLayout;

namespace PlasmaVm
{

class QmpSession;
class ScreenBar;
class ScreenTab;
struct VmEntry;

/// One screen of a VM in a window of its own, or in full screen (SCR-11 to SCR-14).
class ScreenWindow : public QWidget
{
    Q_OBJECT

public:
    /// @p console: 0 for the first screen of the VM. Another one is plugged in while its window is open.
    explicit ScreenWindow(const QUuid &vm, int console = 0);
    ~ScreenWindow() override;

    [[nodiscard]] QUuid vm() const
    {
        return m_vm;
    }
    [[nodiscard]] int console() const
    {
        return m_console;
    }
    [[nodiscard]] ScreenTab *tab() const
    {
        return m_tab;
    }

    /// Shows it as a window, where it was the last time.
    void open();
    /// Shows it in full screen on the monitor of @p origin. @p andClose: the window was only opened for
    /// this, so it closes when full screen ends.
    void openFullScreen(const QWidget *origin, bool andClose);

    void setVm(const VmEntry *entry, QmpSession *session);
    void setSound(bool available, bool muted);
    /// Ends the use of a session that is about to go away.
    void release();

    bool eventFilter(QObject *watched, QEvent *event) override;

Q_SIGNALS:
    void shutDownRequested();
    void tabletRequested();
    void muteRequested(bool muted);
    void typeTextRequested();
    /// The window is about to go away: the main window can show the screen again.
    void closing();

protected:
    void closeEvent(QCloseEvent *event) override;
    void changeEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void toggleFullScreen();
    void leaveFullScreen();
    /// Puts the bar in the window, or lets it lie on the picture.
    void placeBar();
    void showBar();
    void hideBar();
    void showHint();
    void updateTitle();
    void updateBar();

    QUuid m_vm;
    int m_console;
    QString m_name;
    QVBoxLayout *m_layout;
    ScreenBar *m_bar;
    ScreenTab *m_tab;
    QLabel *m_hint;
    QTimer m_hideTimer;
    bool m_barIsLoose = false;
    bool m_closeAfterFullScreen = false;
    bool m_running = false;
};

} // namespace PlasmaVm
