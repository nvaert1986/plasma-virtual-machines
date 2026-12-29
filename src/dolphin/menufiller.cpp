// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "menufiller.h"

#include <KLocalizedString>

#include <QAction>
#include <QIcon>
#include <QMap>
#include <QMenu>
#include <QPointer>

#include <algorithm>
#include <iterator>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

/// An "&" in a name is no shortcut.
QString plain(QString text)
{
    return text.replace(u'&', u"&&"_s);
}

/// Why nothing can be asked of a VM now; empty when it can (DOL-10).
QString obstacleOf(const Query::Vm &vm, MenuFiller::Kind kind)
{
    if (kind == MenuFiller::Kind::Files) {
        return vm.state == "paused"_L1 ? i18n("It is paused") : QString();
    }
    if (vm.state == "stopped"_L1 || vm.state == "running"_L1 || vm.state == "paused"_L1) {
        return {};
    }
    if (vm.state == "starting"_L1 || vm.state == "stopping"_L1) {
        return i18n("It is starting or stopping");
    }
    return i18n("Its state is not known. Open the application to see what is wrong");
}

struct Item {
    QString option;
    QString submenu;
    QString icon;
    /// When there is no VM to choose.
    QString nobody;
};

Item itemOf(MenuFiller::Kind kind)
{
    switch (kind) {
    case MenuFiller::Kind::Iso:
        return {u"--insert"_s,
                i18nc("@title:menu then the names of virtual machines", "Insert Into"),
                u"media-optical"_s,
                i18n("No virtual machine has a CD drive")};
    case MenuFiller::Kind::DiskImage:
        return {u"--attach"_s,
                i18nc("@title:menu then the names of virtual machines", "Attach To"),
                u"drive-harddisk"_s,
                i18n("There are no virtual machines yet")};
    case MenuFiller::Kind::Folder:
        return {u"--share"_s,
                i18nc("@title:menu then the names of virtual machines", "Share With"),
                u"folder-publicshare"_s,
                i18n("There are no virtual machines yet")};
    case MenuFiller::Kind::Files:
    case MenuFiller::Kind::Machine:
        break;
    }
    return {u"--send"_s, i18nc("@title:menu then the names of virtual machines", "Send To"), u"document-send"_s, i18n("No virtual machine is running")};
}

bool isActive(const Query::Vm &vm)
{
    return vm.state == "running"_L1 || vm.state == "paused"_L1;
}

} // namespace

void MenuFiller::addNote(QMenu *menu, const QString &text)
{
    menu->addAction(text)->setEnabled(false);
}

void MenuFiller::fill(QMenu *menu, const Request &request, const QList<Query::Vm> &all, const std::optional<Query::Images> &images, QWidget *window)
{
    menu->clear();
    const auto addOpener = [window](QMenu *to, const QString &icon, const QString &text, const QStringList &arguments) {
        auto *action = to->addAction(QIcon::fromTheme(icon), text);
        QObject::connect(action, &QAction::triggered, action, [window = QPointer<QWidget>(window), arguments] {
            Query::openApplication(window, arguments);
        });
        return action;
    };

    if (request.kind == Kind::Machine) {
        // The application shows what comes over and asks before it makes anything.
        addOpener(menu, u"document-import"_s, i18nc("@action:inmenu", "Import…"), {u"--"_s, request.paths.constFirst()});
        return;
    }
    if (request.kind == Kind::DiskImage) {
        addOpener(menu, u"document-open-folder"_s, i18nc("@action:inmenu", "Browse Files…"), {u"--browse"_s, u"--"_s, request.paths.constFirst()});
    }
    if (request.kind == Kind::DiskImage && images) {
        if (const Query::Image *used = images->find(request.paths.constFirst())) {
            // Two VMs on one image would destroy it (DOL-6).
            for (const Query::User &user : used->users) {
                const QString text = user.asBase ? i18nc("@action:inmenu opens that virtual machine", "Needed by %1", plain(user.name))
                                                 : i18nc("@action:inmenu opens that virtual machine", "Used by %1", plain(user.name));
                addOpener(menu, u"computer"_s, text, {u"--show"_s, u"--vm"_s, user.uuid});
            }
            return;
        }
    }
    if (request.kind == Kind::Iso || request.kind == Kind::DiskImage) {
        addOpener(menu, u"list-add"_s, i18nc("@action:inmenu", "New Virtual Machine…"), {u"--new-vm"_s, u"--"_s, request.paths.constFirst()});
    }

    QList<Query::Vm> vms;
    std::ranges::copy_if(all, std::back_inserter(vms), [&request](const Query::Vm &vm) {
        return !vm.isTemplate && (request.kind != Kind::Iso || !vm.drives.isEmpty()) && (request.kind != Kind::Files || isActive(vm));
    });
    // The ones that run come first (DOL-3).
    std::ranges::stable_sort(vms, [](const Query::Vm &left, const Query::Vm &right) {
        return isActive(left) != isActive(right) ? isActive(left) : left.name.localeAwareCompare(right.name) < 0;
    });

    const Item item = itemOf(request.kind);
    if (vms.isEmpty()) {
        addNote(menu, item.nobody);
        return;
    }
    QMenu *choice = menu->addMenu(QIcon::fromTheme(item.icon), item.submenu);
    choice->setToolTipsVisible(true);
    QMap<QString, QMenu *> groups;
    if (vms.size() > MostWithoutGroups) {
        for (const Query::Vm &vm : std::as_const(vms)) {
            if (!vm.group.isEmpty()) {
                groups.insert(vm.group, nullptr);
            }
        }
        for (auto group = groups.begin(); group != groups.end(); ++group) {
            *group = choice->addMenu(QIcon::fromTheme(u"folder"_s), plain(group.key()));
            (*group)->setToolTipsVisible(true);
        }
    }
    for (const Query::Vm &vm : std::as_const(vms)) {
        QAction *action = addOpener(groups.value(vm.group, choice),
                                    isActive(vm) ? u"media-playback-start"_s : u"computer"_s,
                                    plain(vm.name),
                                    QStringList{item.option, u"--vm"_s, vm.uuid, u"--"_s} + request.paths);
        if (const QString obstacle = obstacleOf(vm, request.kind); !obstacle.isEmpty()) {
            action->setEnabled(false);
            action->setToolTip(obstacle);
        }
    }
}

} // namespace PlasmaVm
