// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "menuplugin.h"

#include "filekinds.h"
#include "menufiller.h"
#include "vmquery.h"

#include <KFileItem>
#include <KFileItemListProperties>
#include <KLocalizedString>
#include <KPluginFactory>

#include <QMenu>
#include <QObject>
#include <QPointer>

#include <algorithm>
#include <memory>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

// NOLINTNEXTLINE(misc-use-internal-linkage)
K_PLUGIN_CLASS_WITH_JSON(MenuPlugin, "menuplugin.json")

MenuPlugin::MenuPlugin(QObject *parent, const QVariantList & /*arguments*/)
    : KAbstractFileItemActionPlugin(parent)
{
}

QList<QAction *> MenuPlugin::actions(const KFileItemListProperties &properties, QWidget *window)
{
    // The application takes no more at a time.
    constexpr qsizetype MaxFiles = 100;
    const KFileItemList items = properties.items();
    if (items.isEmpty() || items.size() > MaxFiles || Query::tool().isEmpty() || Query::application().isEmpty()) {
        return {};
    }
    MenuFiller::Request request;
    bool folder = false;
    for (const KFileItem &item : items) {
        const QString path = FileKinds::pathOf(item);
        if (path.isEmpty()) {
            return {};
        }
        request.paths.append(path);
        folder = folder || item.isDir();
    }
    if (folder) {
        if (items.size() > 1) {
            return {};
        }
        request.kind = MenuFiller::Kind::Folder;
    } else if (!std::ranges::all_of(items, &KFileItem::isFile)) {
        return {};
    } else if (items.size() == 1 && FileKinds::isMachine(items.constFirst())) {
        request.kind = MenuFiller::Kind::Machine;
    } else if (items.size() == 1 && FileKinds::isIso(items.constFirst())) {
        request.kind = MenuFiller::Kind::Iso;
    } else if (items.size() == 1 && FileKinds::isDiskImage(items.constFirst())) {
        request.kind = MenuFiller::Kind::DiskImage;
    }

    // It belongs to the menu, and with it goes what is still being asked.
    auto *action = new QAction(QIcon::fromTheme(u"io.github.nvaert1986.plasmavirtualmachines"_s, QIcon::fromTheme(u"computer"_s)),
                               i18nc("@title:menu", "Virtual Machines"),
                               window);
    auto *menu = new QMenu(window);
    action->setMenu(menu);
    connect(action, &QObject::destroyed, menu, &QObject::deleteLater);
    // The window can stay for days, and this plugin goes with the menu of Dolphin.
    connect(this, &QObject::destroyed, action, &QObject::deleteLater);
    if (request.kind == MenuFiller::Kind::Machine) {
        MenuFiller::fill(menu, request, {}, {}, window);
        return {action};
    }
    MenuFiller::addNote(menu, i18nc("@item:inmenu", "Loading…"));

    // Both questions run next to each other. The menu is filled once, when all answers are there.
    struct Answers {
        std::optional<QList<Query::Vm>> vms;
        std::optional<Query::Images> images;
        int waiting = 1;
    };
    const auto answers = std::make_shared<Answers>();
    const auto arrived = [menu, request, answers, window = QPointer<QWidget>(window)] {
        if (--answers->waiting > 0) {
            return;
        }
        if (answers->vms) {
            MenuFiller::fill(menu, request, *answers->vms, answers->images, window);
        } else {
            menu->clear();
            MenuFiller::addNote(menu, i18n("The virtual machines cannot be listed now"));
        }
    };
    if (request.kind == MenuFiller::Kind::DiskImage) {
        ++answers->waiting;
        Query::ask(menu, {u"image"_s, u"list"_s, u"--json"_s}, [answers, arrived](const Query::Answer &answer) {
            answers->images = answer.ok ? Query::parseImages(answer.output) : std::nullopt;
            arrived();
        });
    }
    Query::ask(menu, {u"list"_s, u"--json"_s}, [answers, arrived](const Query::Answer &answer) {
        answers->vms = answer.ok ? Query::parseVms(answer.output) : std::nullopt;
        arrived();
    });
    return {action};
}

} // namespace PlasmaVm

#include "menuplugin.moc"
