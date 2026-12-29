// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "filesaddress.h"

#include "browse/guestfiles.h"

#include <QUrl>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

std::optional<FilesAddress> FilesAddress::from(const QUrl &url)
{
    QString path = url.path();
    while (path.startsWith(u'/')) {
        path.remove(0, 1);
    }
    while (path.endsWith(u'/')) {
        path.chop(1);
    }
    FilesAddress place;
    place.disk = path.section(u'/', 0, 0);
    const QString part = path.section(u'/', 1, 1);
    if (!part.isEmpty()) {
        bool ok = false;
        place.part = part.toInt(&ok);
        if (!ok || place.part < 0 || QString::number(place.part) != part) {
            return std::nullopt;
        }
        place.path = GuestFiles::nameFromShown(path.section(u'/', 2));
    }
    return place;
}

} // namespace PlasmaVm
