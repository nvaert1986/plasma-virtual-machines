// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Disk images as files: what they are and which VMs need them (CFG-47).

#include "common.h"

#include "manage/imageuse.h"
#include "util/paths.h"

#include <KFormat>
#include <KLocalizedString>

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QLocale>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Cli
{

namespace
{

QJsonArray toJson(const QList<ImageUse::User> &users)
{
    QJsonArray array;
    for (const ImageUse::User &user : users) {
        array.append(QJsonObject{{u"uuid"_s, Paths::uuidText(user.vm)}, {u"name"_s, user.name}, {u"folder"_s, user.folder}, {u"asBase"_s, user.asBase}});
    }
    return array;
}

QString namesOf(const QList<ImageUse::User> &users)
{
    QStringList names;
    for (const ImageUse::User &user : users) {
        names.append(user.asBase ? i18nc("a virtual machine whose disk builds on this image", "%1 (builds on it)", user.name) : user.name);
    }
    return names.join(u", "_s);
}

/// Where a change of the answer shows itself: the settings, the locations and the folders of the VMs.
QStringList placesToWatch(const World &world)
{
    QStringList places{Paths::configDir()};
    places += world.registry.locations();
    places += world.registry.folders();
    for (const KnownVm &vm : world.discovery.vms) {
        places.append(vm.folder);
    }
    places.removeDuplicates();
    return places;
}

int runImageList(const Parsed &parsed)
{
    const Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    const QList<ImageUse::Image> images = ImageUse::all(world->discovery.vms);
    if (parsed.json()) {
        QJsonArray files;
        for (const ImageUse::Image &image : images) {
            files.append(
                QJsonObject{{u"file"_s, image.file}, {u"otherPaths"_s, QJsonArray::fromStringList(image.otherPaths)}, {u"vms"_s, toJson(image.users)}});
        }
        QJsonArray folders;
        for (const KnownVm &vm : world->discovery.vms) {
            folders.append(vm.folder);
        }
        printJson(QJsonObject{{u"images"_s, files},
                              {u"folders"_s, folders},
                              {u"watch"_s, QJsonArray::fromStringList(placesToWatch(*world))},
                              {u"marks"_s, ImageUse::marksAreShown()}});
        return Exit::Success;
    }
    QList<QStringList> rows{{i18nc("column", "VIRTUAL MACHINES"), i18nc("column", "FILE")}};
    for (const ImageUse::Image &image : images) {
        rows.append({namesOf(image.users), image.file});
    }
    printTable(rows);
    return Exit::Success;
}

int runImageInfo(const Parsed &parsed)
{
    const QString file = QDir::cleanPath(QFileInfo(parsed.positional.at(0)).absoluteFilePath());
    const Result<World> world = loadWorld();
    if (!world) {
        return reportError(world.error());
    }
    const QList<ImageUse::User> users = ImageUse::usersOf(file, world->discovery.vms);
    const Result<ImageUse::Properties> image = ImageUse::properties(file, users);
    if (!image) {
        return reportError(image.error());
    }
    if (parsed.json()) {
        QJsonArray snapshots;
        for (const ImageUse::SnapshotInside &snapshot : image->snapshots) {
            snapshots.append(QJsonObject{{u"name"_s, snapshot.name}, {u"created"_s, snapshot.created.toString(Qt::ISODate)}});
        }
        QJsonObject object{{u"file"_s, file},
                           {u"format"_s, image->format},
                           {u"actualSizeBytes"_s, image->actualSizeBytes},
                           {u"encrypted"_s, image->encrypted},
                           {u"snapshots"_s, snapshots},
                           {u"vms"_s, toJson(users)}};
        if (image->virtualSizeBytes) {
            object.insert(u"virtualSizeBytes"_s, *image->virtualSizeBytes);
        }
        if (!image->backingFile.isEmpty()) {
            object.insert(u"backingFile"_s, image->backingFile);
        }
        printJson(object);
        return Exit::Success;
    }
    const KFormat format;
    out() << i18n("Format: %1", image->format) << u"\n"_s;
    if (image->virtualSizeBytes) {
        out() << i18n("Size for the guest: %1", format.formatByteSize(static_cast<double>(*image->virtualSizeBytes))) << u"\n"_s;
    }
    out() << i18n("Space in use: %1", format.formatByteSize(static_cast<double>(image->actualSizeBytes))) << u"\n"_s;
    out() << (image->encrypted ? i18n("Encrypted: yes") : i18n("Encrypted: no")) << u"\n"_s;
    if (!image->backingFile.isEmpty()) {
        out() << i18n("Builds on: %1", image->backingFile) << u"\n"_s;
    }
    for (const ImageUse::SnapshotInside &snapshot : image->snapshots) {
        out() << i18n("Snapshot: %1, %2", snapshot.name, QLocale().toString(snapshot.created, QLocale::ShortFormat)) << u"\n"_s;
    }
    if (!users.isEmpty()) {
        out() << i18n("Used by: %1", namesOf(users)) << u"\n"_s;
    }
    out().flush();
    return Exit::Success;
}

} // namespace

QList<CommandSpec> imageCommands()
{
    return {
        CommandSpec{{u"image"_s, u"list"_s}, {}, 0, 0, i18n("List the disk images that virtual machines need."), {jsonOption()}, runImageList},
        CommandSpec{{u"image"_s, u"info"_s},
                    u"<file>"_s,
                    1,
                    1,
                    i18n("Show what a disk image is and which virtual machines need it. The image is not changed, and no other file is opened."),
                    {jsonOption()},
                    runImageInfo},
    };
}

} // namespace PlasmaVm::Cli
