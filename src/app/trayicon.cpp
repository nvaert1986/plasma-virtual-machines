// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "trayicon.h"

#include "vmlistmodel.h"

#include <KLocalizedString>
#include <KStatusNotifierItem>

#include <QApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QDBusVariant>
#include <QFont>
#include <QPainter>
#include <QPixmap>
#include <QPointer>

#include <algorithm>
#include <array>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr QLatin1StringView WatcherService("org.kde.StatusNotifierWatcher");
constexpr QLatin1StringView WatcherPath("/StatusNotifierWatcher");

/// How long the tray may be away, for example while the panel starts again, before the window comes back.
constexpr int GoneMs = 10000;

bool isUp(const VmEntry &entry)
{
    return entry.status && entry.state() != VmState::Stopped;
}

/// An ampersand in the name of a VM is not a shortcut.
QString menuText(QString text)
{
    return text.replace(u'&', "&&"_L1);
}

} // namespace

TrayIcon::TrayIcon(QObject *parent)
    : QObject(parent)
    , m_menu(std::make_unique<QMenu>())
{
    m_goneTimer.setSingleShot(true);
    m_goneTimer.setInterval(GoneMs);
    connect(&m_goneTimer, &QTimer::timeout, this, [this] {
        setAvailable(false);
    });
    setEntries({});
}

TrayIcon::~TrayIcon()
{
    if (m_item != nullptr) {
        // The item deletes the menu that it was given, but not always.
        const QPointer<QMenu> menu = m_menu.release();
        delete m_item;
        delete menu.data();
    }
}

void TrayIcon::attach()
{
    if (m_item != nullptr) {
        return;
    }
    m_item = new KStatusNotifierItem(u"plasma-virtual-machines"_s, this);
    m_item->setCategory(KStatusNotifierItem::ApplicationStatus);
    m_item->setStatus(KStatusNotifierItem::Active);
    m_item->setTitle(i18n("Plasma Virtual Machines"));
    // They would add a second way to quit that does not know about the window.
    m_item->setStandardActionsEnabled(false);
    m_item->setContextMenu(m_menu.get());
    m_item->setIconByPixmap(icon(0));
    connect(m_item, &KStatusNotifierItem::activateRequested, this, &TrayIcon::activated);

    auto *services = new QDBusServiceWatcher(WatcherService, QDBusConnection::sessionBus(), QDBusServiceWatcher::WatchForOwnerChange, this);
    connect(services, &QDBusServiceWatcher::serviceOwnerChanged, this, &TrayIcon::askForHost);
    for (const QLatin1StringView signal : {"StatusNotifierHostRegistered"_L1, "StatusNotifierHostUnregistered"_L1}) {
        if (!QDBusConnection::sessionBus().connect(WatcherService, WatcherPath, WatcherService, signal, this, SLOT(askForHost()))) {
            qWarning("Cannot follow the system tray");
        }
    }
    askForHost();
}

void TrayIcon::askForHost()
{
    QDBusMessage question = QDBusMessage::createMethodCall(WatcherService, WatcherPath, u"org.freedesktop.DBus.Properties"_s, u"Get"_s);
    question.setArguments({QString(WatcherService), u"IsStatusNotifierHostRegistered"_s});
    auto *answer = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(question, 5000), this);
    connect(answer, &QDBusPendingCallWatcher::finished, this, [this, answer] {
        answer->deleteLater();
        const QDBusPendingReply<QDBusVariant> reply = *answer;
        if (!reply.isError() && reply.value().variant().toBool()) {
            m_goneTimer.stop();
            setAvailable(true);
        } else if (m_available) {
            m_goneTimer.start();
        }
    });
}

void TrayIcon::setAvailable(bool available)
{
    if (std::exchange(m_available, available) != available) {
        Q_EMIT availableChanged(available);
    }
}

void TrayIcon::say(const QString &title, const QString &text)
{
    if (m_item != nullptr) {
        m_item->showMessage(title, text, u"io.github.nvaert1986.plasmavirtualmachines"_s);
    }
}

QIcon TrayIcon::icon(int running)
{
    QIcon logo = QIcon::fromTheme(u"io.github.nvaert1986.plasmavirtualmachines"_s);
    if (running <= 0) {
        return logo;
    }
    QIcon result;
    for (const int size : {16, 22, 24, 32, 44, 48, 64}) {
        QPixmap picture = logo.pixmap(QSize(size, size), 1.0);
        if (picture.isNull()) {
            continue;
        }
        QPainter painter(&picture);
        painter.setRenderHint(QPainter::Antialiasing);
        const double diameter = size * 0.62;
        const QRectF place(size - diameter, size - diameter, diameter, diameter);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0x1b, 0x9e, 0x4b));
        painter.drawEllipse(place);
        QFont font = QApplication::font();
        font.setBold(true);
        font.setPixelSize(std::max(7, static_cast<int>(diameter * 0.78)));
        painter.setFont(font);
        painter.setPen(Qt::white);
        painter.drawText(place, Qt::AlignCenter, running > 9 ? u"+"_s : QString::number(running));
        painter.end();
        result.addPixmap(picture);
    }
    return result;
}

void TrayIcon::setEntries(const QList<VmEntry> &entries)
{
    QStringList shown;
    QStringList running;
    for (const VmEntry &entry : entries) {
        const QString name = displayName(entry);
        shown.append(entry.vm.folder + u'\n' + name + u'\n' + stateText(entry));
        if (isUp(entry)) {
            running.append(name);
        }
    }
    if (!m_menu->isEmpty() && shown == m_shown) {
        return;
    }
    m_shown = shown;
    const auto count = static_cast<int>(running.size());
    if (count == 0) {
        m_summary = i18n("No virtual machine is running");
    } else {
        constexpr qsizetype MaxNames = 10;
        const qsizetype more = running.size() - MaxNames;
        m_summary = i18np("One virtual machine is running:", "%1 virtual machines are running:", count) + u'\n'
            + running.first(std::min(running.size(), MaxNames)).join(u'\n');
        if (more > 0) {
            m_summary += u'\n' + i18np("and one more", "and %1 more", static_cast<int>(more));
        }
    }
    rebuildMenu(entries);
    if (m_item != nullptr) {
        const QIcon picture = icon(count);
        m_item->setIconByPixmap(picture);
        m_item->setToolTip(picture, i18n("Plasma Virtual Machines"), m_summary.toHtmlEscaped().replace(u'\n', "<br/>"_L1));
    }
}

void TrayIcon::addAction(QMenu *menu, const QString &iconName, const QString &text, const QString &folder, FolderSignal signal)
{
    QAction *action = menu->addAction(QIcon::fromTheme(iconName), text);
    connect(action, &QAction::triggered, this, [this, folder, signal] {
        Q_EMIT(this->*signal)(folder);
    });
}

void TrayIcon::rebuildMenu(const QList<VmEntry> &entries)
{
    m_menu->clear();
    const QList<QMenu *> old = m_menu->findChildren<QMenu *>(Qt::FindDirectChildrenOnly);
    for (QMenu *menu : old) {
        menu->deleteLater();
    }
    QAction *show = m_menu->addAction(QIcon::fromTheme(u"window"_s), i18nc("@action:inmenu", "Open Plasma Virtual Machines"));
    show->setObjectName("tray_show"_L1);
    connect(show, &QAction::triggered, this, &TrayIcon::showRequested);
    m_menu->addSeparator();
    QMenu *stopped = nullptr;
    for (const VmEntry &entry : entries) {
        if (!entry.status) {
            continue;
        }
        const QString folder = entry.vm.folder;
        const QString name = menuText(displayName(entry));
        if (isTemplate(entry)) {
            continue;
        }
        if (entry.state() == VmState::Stopped) {
            if (stopped == nullptr) {
                stopped = new QMenu(i18nc("@title:menu", "Start"), m_menu.get());
                stopped->setIcon(QIcon::fromTheme(u"media-playback-start"_s));
                stopped->setObjectName("tray_start"_L1);
            }
            addAction(stopped, u"media-playback-start"_s, name, folder, &TrayIcon::startRequested);
            continue;
        }
        QMenu *menu =
            m_menu->addMenu(QIcon::fromTheme(u"computer"_s), i18nc("@title:menu %1 is a virtual machine, %2 its state", "%1 (%2)", name, stateText(entry)));
        addAction(menu, u"video-display"_s, i18nc("@action:inmenu", "Open"), folder, &TrayIcon::openRequested);
        if (entry.state() == VmState::Running) {
            addAction(menu, u"media-playback-pause"_s, i18nc("@action:inmenu", "Pause"), folder, &TrayIcon::pauseRequested);
            addAction(menu, u"system-shutdown"_s, i18nc("@action:inmenu", "Shut Down"), folder, &TrayIcon::shutDownRequested);
        } else if (entry.state() == VmState::Paused) {
            addAction(menu, u"media-playback-start"_s, i18nc("@action:inmenu", "Resume"), folder, &TrayIcon::resumeRequested);
        }
    }
    if (stopped != nullptr) {
        m_menu->addMenu(stopped);
    }
    m_menu->addSeparator();
    QAction *quit = m_menu->addAction(QIcon::fromTheme(u"application-exit"_s), i18nc("@action:inmenu", "Quit"));
    quit->setObjectName("tray_quit"_L1);
    connect(quit, &QAction::triggered, this, &TrayIcon::quitRequested);
}

} // namespace PlasmaVm
