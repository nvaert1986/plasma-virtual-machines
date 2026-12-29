// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "notify/desktopnotice.h"

#include <KLocalizedString>

#include <QDBusConnection>
#include <QDBusMessage>
#include <QFile>
#include <QStringList>
#include <QVariantMap>

using namespace Qt::StringLiterals;

namespace PlasmaVm::DesktopNotice
{

void send(const QString &event, const QString &title, const QString &text)
{
    // A test never reaches the desktop (TST-42).
    if (qEnvironmentVariableIsSet("PLASMA_VM_UNIT_PREFIX")) {
        QFile file(qEnvironmentVariable("PLASMA_VM_NOTICE_FILE"));
        if (!file.fileName().isEmpty() && file.open(QIODevice::Append)) {
            file.write((event + u'|' + title + u'|' + text + u'\n').toUtf8());
        }
        return;
    }
    QDBusMessage message = QDBusMessage::createMethodCall(u"org.freedesktop.Notifications"_s,
                                                          u"/org/freedesktop/Notifications"_s,
                                                          u"org.freedesktop.Notifications"_s,
                                                          u"Notify"_s);
    const QVariantMap hints{{u"desktop-entry"_s, u"io.github.nvaert1986.plasmavirtualmachines"_s},
                            {u"x-kde-appname"_s, u"plasma-virtual-machines"_s},
                            {u"x-kde-eventId"_s, event}};
    constexpr int DefaultTime = -1;
    message.setArguments(
        {i18n("Plasma Virtual Machines"), 0U, u"io.github.nvaert1986.plasmavirtualmachines"_s, title, text.toHtmlEscaped(), QStringList(), hints, DefaultTime});
    // The program may end right after this, so it waits until the message is on its way.
    (void)QDBusConnection::sessionBus().call(message, QDBus::Block, 5000);
}

} // namespace PlasmaVm::DesktopNotice
