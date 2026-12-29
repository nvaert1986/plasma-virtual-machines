// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "screenpreferences.h"
#include "lifecycle/vmmonitor.h"

#include <QImage>
#include <QList>
#include <QPointer>
#include <QStringList>
#include <QUuid>
#include <QWidget>

#include <QTimer>

#include <memory>

class KMessageWidget;
class QLabel;
class QMimeData;
class QPushButton;
class QScrollArea;
class QStackedWidget;

namespace PlasmaVm
{

class ClipboardBridge;
class DisplayClient;
class FileTransfer;
class ScreenFollower;
class ScreenWidget;

/// What is known about the agent of SPICE in the guest (AGT-3).
enum class AgentState {
    /// The VM is not running.
    None,
    /// The VM was started without a channel for it.
    NoChannel,
    Silent,
    Answers,
};

/// The Screen tab: the guest's screen, or why there is none.
class ScreenTab : public QWidget
{
    Q_OBJECT

public:
    /// @p console: 0 for the first screen of the VM. The other ones exist for the guest as long as they are
    /// shown (SCR-25).
    explicit ScreenTab(QWidget *parent = nullptr, int console = 0);
    ~ScreenTab() override;

    /// Shows the VM @p entry, whose monitor connection is @p session when it runs.
    void setVm(const VmEntry *entry, QmpSession *session);
    /// Ends the use of a session that is about to go away.
    void release();

    /// Keys pressed together in the guest, by Linux key code (SCR-5).
    void sendCombination(const QList<uint> &codes);
    /// The present picture, or a null image.
    [[nodiscard]] QImage picture() const;
    void focusScreen();
    [[nodiscard]] QWidget *screenWidget() const;

    [[nodiscard]] const ScreenPreferences &preferences() const
    {
        return m_preferences;
    }
    /// Both are remembered for the VM.
    void setScaling(PlasmaVm::Scaling scaling);
    void setShortcutsToGuest(bool on);
    void setFollowWindow(bool on);
    /// The clipboard is the same for all screens of the VM, wherever they are (CLP-1).
    [[nodiscard]] PlasmaVm::ClipboardMode clipboard() const;
    void setClipboard(PlasmaVm::ClipboardMode mode);
    [[nodiscard]] AgentState agentState() const;
    /// In full screen the shortcuts always go to the guest (SCR-19).
    void setFullScreen(bool on);
    /// The mouse belongs to the guest.
    [[nodiscard]] bool isCaptured() const;
    /// Asks whether these files may go to the guest, and sends them (USE-7).
    void offerFiles(const QStringList &files);
    /// The screen of the VM is in a window of its own: QEMU serves one place at a time.
    void setElsewhere(bool elsewhere);

    bool eventFilter(QObject *watched, QEvent *event) override;

Q_SIGNALS:
    void leaveRequested();
    void fullScreenRequested();
    void capturedChanged(bool captured);
    /// The user wants the screen back from its own window.
    void returnRequested();
    /// The user wants a tablet added to the VM (SCR-7).
    void tabletRequested();
    /// Whether there is a picture may have changed.
    void pictureChanged();
    void agentChanged();

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void setAgentOf(QmpSession *session);
    void sendFiles(const QStringList &files, qint64 total);
    /// The files of a drop, or nothing when it has something else too.
    [[nodiscard]] static QStringList filesOf(const QMimeData *data);
    void updateRoom();
    void showNotice(const QString &text);
    void placeNotice();
    void letGo();
    void updateView();
    void loadPreferences(const QUuid &vm);
    void applyShortcuts();

    KMessageWidget *m_message;
    QStackedWidget *m_stack;
    QWidget *m_empty;
    QLabel *m_placeholder;
    QPushButton *m_return;
    QScrollArea *m_area;
    ScreenWidget *m_screen;
    int m_console;
    std::shared_ptr<DisplayClient> m_client;
    /// Also when the screen is elsewhere, because the menus are about the VM.
    std::shared_ptr<ClipboardBridge> m_clipboard;
    QPointer<QmpSession> m_agentSession;
    ScreenFollower *m_follower;
    QLabel *m_notice;
    QTimer m_noticeTimer;
    QPointer<QmpSession> m_session;
    QUuid m_uuid;
    QString m_name;
    QPointer<FileTransfer> m_transfer;
    QString m_failure;
    ScreenPreferences m_preferences;
    bool m_fullScreen = false;
    bool m_elsewhere = false;
    bool m_running = false;
    bool m_tablet = false;
    bool m_hasDisplay = true;
    /// The connection to the VM as it was started, also when its screen is not shown here.
    QPointer<QmpSession> m_started;
};

} // namespace PlasmaVm
