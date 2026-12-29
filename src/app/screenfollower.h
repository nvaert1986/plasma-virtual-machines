// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QObject>
#include <QSize>
#include <QTimer>

#include <memory>

namespace PlasmaVm
{

class DisplayClient;
class GuestAgent;

/// Asks a guest to use the size that its screen has in the application (SCR-27 to SCR-31).
class ScreenFollower : public QObject
{
    Q_OBJECT

public:
    /// Smaller than this helps nobody, and some systems refuse it.
    static constexpr QSize Smallest{640, 480};
    /// How long the window must keep its size.
    static constexpr int QuietMs = 400;
    /// How long a guest has to follow by itself before its agent is asked.
    static constexpr int PatienceMs = 1500;

    explicit ScreenFollower(QObject *parent = nullptr);

    /// Without a @p client there is nothing to follow. @p agent may be null.
    void setGuest(std::shared_ptr<DisplayClient> client, std::shared_ptr<GuestAgent> agent, int console);
    void setEnabled(bool enabled);
    /// The room for the picture, in pixels of the monitor. An empty size while it is not shown.
    void setRoom(const QSize &room);

    /// The size to ask for: not too small, and even, because a screen of a guest cannot be odd.
    [[nodiscard]] static QSize wanted(const QSize &room);

private:
    void ask();
    void askAgent();
    /// Whether the guest has the size, or as near as it can: many systems round it down to 8 pixels.
    [[nodiscard]] bool hasIt(const QSize &size) const;

    std::shared_ptr<DisplayClient> m_client;
    std::shared_ptr<GuestAgent> m_agent;
    QTimer m_quiet;
    QTimer m_patience;
    QSize m_room;
    int m_console = 0;
    bool m_enabled = false;
};

} // namespace PlasmaVm
