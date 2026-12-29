// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "vmquery.h"

#include <QStringList>

#include <optional>

class QMenu;
class QWidget;

/// Fills the submenu of the menu plugin.
namespace PlasmaVm::MenuFiller
{

/// More VMs than this are in submenus with their groups (DOL-11).
inline constexpr qsizetype MostWithoutGroups = 12;

enum class Kind {
    Iso,
    DiskImage,
    Machine,
    Folder,
    Files
};

struct Request {
    Kind kind = Kind::Files;
    QStringList paths;
};

void fill(QMenu *menu, const Request &request, const QList<Query::Vm> &vms, const std::optional<Query::Images> &images, QWidget *window);
/// A line that says something and does nothing.
void addNote(QMenu *menu, const QString &text);

} // namespace PlasmaVm::MenuFiller
