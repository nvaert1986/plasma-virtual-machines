// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "newvmname.h"

#include "config/vmconfig.h"

#include <KLocalizedString>

#include <QDir>
#include <QFileInfo>

namespace PlasmaVm
{

QString problemWithLocation(const QString &location)
{
    return QFileInfo(location).isDir() ? QString() : i18n("Choose a folder for the location.");
}

QString problemWithNewVm(const QString &name, const QString &location, const QStringList &taken)
{
    if (!isValidVmName(name)) {
        return i18n("A name has 1 to 64 letters, digits, dots, underscores and hyphens, and starts with a letter or digit.");
    }
    if (taken.contains(name, Qt::CaseInsensitive)) {
        return i18n("A virtual machine named \"%1\" already exists.", name);
    }
    if (const QString problem = problemWithLocation(location); !problem.isEmpty()) {
        return problem;
    }
    if (QFileInfo::exists(QDir(location).filePath(name))) {
        return i18n("There is already a folder with this name.");
    }
    return {};
}

} // namespace PlasmaVm
