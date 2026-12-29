// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "display/listener.h"
#include "util/result.h"

#include <QImage>
#include <QList>
#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QRect>
#include <QSet>
#include <QSize>
#include <QString>
#include <QTimer>

#include <memory>

class QJsonArray;

namespace PlasmaVm
{

class QmpSession;

enum class MouseButton : uint {
    Left = 0,
    Middle = 1,
    Right = 2,
    WheelUp = 3,
    WheelDown = 4,
    Side = 5,
    Extra = 6,
    WheelLeft = 7,
    WheelRight = 8,
};

/// Shows and controls one screen of a running VM over QEMU's D-Bus display (SCR-1).
///
/// QEMU has a "console" for each screen, all on one connection. The client of the first screen makes
/// that connection; the clients of the other screens use it (SCR-24).
///
/// QEMU is the D-Bus server on both connections used here: one for calls to QEMU, one on
/// which it calls the listener. For each, this class listens on a socket in the VM's runtime
/// directory, lets QtDBus connect to it and hands the other end to QEMU. The socket files
/// are gone again right after, so nothing else can connect.
class DisplayClient : public QObject
{
    Q_OBJECT

public:
    /// @p session must be the session monitor of the VM and outlive this object.
    DisplayClient(QmpSession *session, QString runtimeDir, QObject *parent = nullptr);
    /// Screen number @p console, from 1 on, of the VM of @p first.
    DisplayClient(std::shared_ptr<DisplayClient> first, int console, QObject *parent = nullptr);
    ~DisplayClient() override;

    /// The client of a screen, which is made when nobody uses it yet. QEMU accepts one connection for
    /// each VM, so all windows have to share it.
    [[nodiscard]] static std::shared_ptr<DisplayClient> shared(QmpSession *session, const QString &runtimeDir, int console);

    /// For the other screens than the first: tells the guest that there is a monitor of @p size, or
    /// that there is none any more (SCR-25). Until then the output is off.
    void plugIn(const QSize &size);
    void unplug();
    [[nodiscard]] bool isPluggedIn() const
    {
        return !m_monitor.isEmpty();
    }

    /// Whether the guest's picture is wanted. While it is not, QEMU sends nothing and the
    /// hidden screen costs no processor time. Off at first.
    void setListening(bool listening);

    /// For tests and for a QEMU without it: do not offer shared memory. Before setListening().
    void setSharedMemoryAllowed(bool allowed);

    /// True when calls to QEMU can be made.
    [[nodiscard]] bool isConnected() const
    {
        return m_connected;
    }

    /// The latest picture; null while there is none.
    [[nodiscard]] QImage image() const;
    [[nodiscard]] bool usesSharedMemory() const;

    /// The guest has a tablet that takes positions instead of movements (SCR-7).
    [[nodiscard]] bool isPointerAbsolute() const
    {
        return m_pointerAbsolute;
    }

    /// Keys by Linux key code. Codes a PC keyboard lacks are ignored.
    void pressKey(uint linuxCode);
    void releaseKey(uint linuxCode);
    /// Releases every key and button that is still down (SCR-6).
    void releaseAll();
    /// Presses keys one after the other and releases them again (SCR-5).
    void sendCombination(const QList<uint> &linuxCodes);

    /// Position in guest pixels.
    void movePointer(const QPoint &position);
    /// A movement, for a guest without a tablet (SCR-21).
    void moveRelative(const QPoint &distance);
    void pressButton(MouseButton button);
    void releaseButton(MouseButton button);

Q_SIGNALS:
    void connectedChanged(bool connected);
    void frameReplaced();
    void frameUpdated(const QRect &area);
    void cursorChanged(const QImage &cursor, const QPoint &hotSpot);
    void pointerModeChanged(bool absolute);
    /// The screen cannot be shown; @p reason is for the user.
    void failed(const QString &reason);

private:
    void connectMain();
    void disconnectAll();
    void startListener();
    void stopListener();
    void finishConnecting();
    void send(const QString &interface, const QString &method, const QVariantList &arguments);
    void attach();
    void sendMonitor();
    [[nodiscard]] QString consolePath() const;
    [[nodiscard]] DisplayClient *first();
    /// The other screens that have a monitor now.
    [[nodiscard]] QList<DisplayClient *> activeScreens() const;
    /// Whether positions have to be calculated for all screens together.
    [[nodiscard]] bool hasSeveralScreens();
    void sendInput(const QJsonArray &events);
    void sendButton(MouseButton button, bool down);

private Q_SLOTS:
    void onPropertiesChanged(const QString &interface, const QVariantMap &changed, const QStringList &invalidated);

private:
    /// For the other screens only.
    std::shared_ptr<DisplayClient> m_first;
    int m_console = 0;
    /// Clients of the other screens, for the first one only.
    QList<DisplayClient *> m_others;
    /// The monitor the guest sees; empty while there is none.
    QSize m_monitor;
    /// Resolution of the guest, also while nobody looks.
    QSize m_size;
    QPointer<QmpSession> m_session;
    QString m_runtimeDir;
    QString m_mainName;
    QString m_listenerName;
    std::unique_ptr<DisplayListener> m_listener;
    QTimer m_restartTimer;
    QSet<uint> m_keysDown;
    QSet<uint> m_buttonsDown;
    bool m_wanted = false;
    bool m_allowSharedMemory = true;
    bool m_connected = false;
    bool m_pointerAbsolute = false;
};

} // namespace PlasmaVm
