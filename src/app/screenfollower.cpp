// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "screenfollower.h"

#include "display/displayclient.h"
#include "display/guestagent.h"

#include <utility>

namespace PlasmaVm
{

ScreenFollower::ScreenFollower(QObject *parent)
    : QObject(parent)
{
    m_quiet.setSingleShot(true);
    m_quiet.setInterval(QuietMs);
    connect(&m_quiet, &QTimer::timeout, this, &ScreenFollower::ask);
    m_patience.setSingleShot(true);
    m_patience.setInterval(PatienceMs);
    connect(&m_patience, &QTimer::timeout, this, &ScreenFollower::askAgent);
}

void ScreenFollower::setGuest(std::shared_ptr<DisplayClient> client, std::shared_ptr<GuestAgent> agent, int console)
{
    if (m_agent) {
        m_agent->disconnect(this);
    }
    if (m_client) {
        m_client->disconnect(this);
    }
    m_client = std::move(client);
    m_agent = std::move(agent);
    m_console = console;
    m_patience.stop();
    if (m_client) {
        connect(m_client.get(), &DisplayClient::connectedChanged, &m_quiet, qOverload<>(&QTimer::start));
    }
    if (m_agent) {
        // Somebody logged in, and the desktop has a size of its own.
        connect(m_agent.get(), &GuestAgent::readyChanged, &m_quiet, qOverload<>(&QTimer::start));
    }
    m_quiet.start();
}

void ScreenFollower::setEnabled(bool enabled)
{
    if (std::exchange(m_enabled, enabled) != enabled) {
        m_patience.stop();
        m_quiet.start();
    }
}

void ScreenFollower::setRoom(const QSize &room)
{
    if (std::exchange(m_room, room) != room) {
        m_patience.stop();
        m_quiet.start();
    }
}

QSize ScreenFollower::wanted(const QSize &room)
{
    const QSize size = room.expandedTo(Smallest);
    return {size.width() / 2 * 2, size.height() / 2 * 2};
}

bool ScreenFollower::hasIt(const QSize &size) const
{
    const QSize present = m_client->image().size();
    return present.height() == size.height() && present.width() <= size.width() && present.width() > size.width() - 8;
}

void ScreenFollower::ask()
{
    if (!m_enabled || !m_client || m_room.isEmpty()) {
        return;
    }
    // Also when the guest has this size now: it may be about to take another one.
    m_client->plugIn(wanted(m_room));
    m_patience.start();
}

void ScreenFollower::askAgent()
{
    // Without a picture the guest is not at work, or it switched its screen off.
    if (!m_enabled || !m_client || !m_agent || m_room.isEmpty() || m_client->image().isNull()) {
        return;
    }
    if (const QSize size = wanted(m_room); !hasIt(size)) {
        m_agent->setMonitor(m_console, size);
    }
}

} // namespace PlasmaVm
