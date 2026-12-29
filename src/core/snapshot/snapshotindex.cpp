// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "snapshot/snapshotindex.h"

#include "config/jsonreader.h"
#include "util/fileio.h"

#include <KLocalizedString>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSet>
#include <QTimeZone>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

bool isId(const QString &text)
{
    static const QRegularExpression expression(u"^[0-9a-f]{8}\\z"_s);
    return expression.match(text).hasMatch();
}

bool isUsableName(const QString &name)
{
    return !name.isEmpty() && name.size() <= SnapshotIndex::MaxNameLength && name == name.trimmed() && !containsControlCharacters(name);
}

bool isUsableDescription(QString text)
{
    if (text.size() > SnapshotIndex::MaxDescriptionLength) {
        return false;
    }
    text.remove(u'\n').remove(u'\t');
    return !containsControlCharacters(text);
}

/// Every snapshot has to lead to one without a parent.
bool hasLoop(const SnapshotIndex &index)
{
    for (const Snapshot &snapshot : index.snapshots) {
        const Snapshot *next = &snapshot;
        qsizetype steps = 0;
        while (next != nullptr && !next->parent.isEmpty()) {
            if (++steps > index.snapshots.size()) {
                return true;
            }
            next = index.find(next->parent);
        }
    }
    return false;
}

} // namespace

QByteArray SnapshotIndex::toJson() const
{
    QJsonArray array;
    for (const Snapshot &snapshot : snapshots) {
        QJsonObject item{
            {u"id"_s, snapshot.id},
            {u"name"_s, snapshot.name},
            {u"description"_s, snapshot.description},
            {u"created"_s, snapshot.created.toUTC().toString(Qt::ISODate)},
            {u"parent"_s, snapshot.parent},
            {u"hasState"_s, snapshot.hasState},
            {u"wasRunning"_s, snapshot.wasRunning},
        };
        if (snapshot.automatic) {
            item.insert(u"automatic"_s, true);
        }
        array.append(item);
    }
    return QJsonDocument(QJsonObject{{u"formatVersion"_s, Version}, {u"current"_s, current}, {u"snapshots"_s, array}}).toJson(QJsonDocument::Indented);
}

Result<SnapshotIndex> SnapshotIndex::fromJson(const QByteArray &data)
{
    const auto damaged = [](const QStringList &details) {
        return Error{ErrorCode::InvalidConfig, i18n("The list of snapshots is damaged."), details};
    };
    const QJsonDocument document = data.size() <= MaxBytes ? QJsonDocument::fromJson(data) : QJsonDocument();
    if (!document.isObject()) {
        return fail(damaged({}));
    }
    QList<ConfigIssue> issues;
    SnapshotIndex index;
    JsonObjectReader reader(document.object(), u"$"_s, &issues);
    (void)reader.readInteger("formatVersion"_L1, Version, Version);
    index.current = reader.readString("current"_L1).value_or(QString());
    const QJsonArray array = reader.readArray("snapshots"_L1, MaxSnapshots).value_or(QJsonArray());
    reader.finish();
    QSet<QString> ids;
    for (qsizetype i = 0; i < array.size(); ++i) {
        const QString path = u"$.snapshots[%1]"_s.arg(i);
        if (!array.at(i).isObject()) {
            issues.append(ConfigIssue{path, i18n("must be an object")});
            continue;
        }
        JsonObjectReader item(array.at(i).toObject(), path, &issues);
        Snapshot snapshot;
        snapshot.id = item.readString("id"_L1).value_or(QString());
        snapshot.name = item.readString("name"_L1).value_or(QString());
        snapshot.description = item.readString("description"_L1).value_or(QString());
        snapshot.created = QDateTime::fromString(item.readString("created"_L1).value_or(QString()), Qt::ISODate);
        snapshot.parent = item.readString("parent"_L1).value_or(QString());
        snapshot.hasState = item.readBool("hasState"_L1).value_or(false);
        snapshot.wasRunning = item.readBool("wasRunning"_L1).value_or(false);
        if (array.at(i).toObject().contains("automatic"_L1)) {
            snapshot.automatic = item.readBool("automatic"_L1).value_or(false);
        }
        item.finish();
        if (!isId(snapshot.id) || ids.contains(snapshot.id)) {
            issues.append(ConfigIssue{path + u".id"_s, i18n("is not a usable identifier")});
        }
        if (!isUsableName(snapshot.name)) {
            issues.append(ConfigIssue{path + u".name"_s, i18n("is not a usable name")});
        }
        if (!isUsableDescription(snapshot.description)) {
            issues.append(ConfigIssue{path + u".description"_s, i18n("is too long or has characters that cannot be shown")});
        }
        if (!snapshot.created.isValid()) {
            issues.append(ConfigIssue{path + u".created"_s, i18n("is not a time")});
        }
        snapshot.created = snapshot.created.toUTC();
        ids.insert(snapshot.id);
        index.snapshots.append(snapshot);
    }
    for (const Snapshot &snapshot : std::as_const(index.snapshots)) {
        if (!snapshot.parent.isEmpty() && !ids.contains(snapshot.parent)) {
            issues.append(ConfigIssue{u"$.snapshots"_s, i18n("%1 comes after a snapshot that does not exist", snapshot.id)});
        }
    }
    if (!index.current.isEmpty() && !ids.contains(index.current)) {
        issues.append(ConfigIssue{u"$.current"_s, i18n("does not exist")});
    }
    if (issues.isEmpty() && hasLoop(index)) {
        issues.append(ConfigIssue{u"$.snapshots"_s, i18n("the snapshots follow each other in a circle")});
    }
    if (!issues.isEmpty()) {
        return fail(damaged(issueTexts(issues)));
    }
    return index;
}

const Snapshot *SnapshotIndex::find(const QString &id) const
{
    const auto found = std::ranges::find(snapshots, id, &Snapshot::id);
    return found == snapshots.end() ? nullptr : &*found;
}

Result<Snapshot> SnapshotIndex::lookUp(const QString &reference) const
{
    if (const Snapshot *byId = find(reference)) {
        return *byId;
    }
    QList<Snapshot> found;
    std::ranges::copy_if(snapshots, std::back_inserter(found), [&reference](const Snapshot &snapshot) {
        return snapshot.name.compare(reference, Qt::CaseInsensitive) == 0;
    });
    if (found.size() == 1) {
        return found.constFirst();
    }
    if (found.isEmpty()) {
        return fail(ErrorCode::NotFound, i18n("There is no snapshot \"%1\".", reference));
    }
    return fail(ErrorCode::Usage, i18n("More than one snapshot is called \"%1\". Use its identifier.", reference));
}

QString SnapshotIndex::newId() const
{
    QString id;
    do {
        id = u"%1"_s.arg(QRandomGenerator::global()->generate(), 8, 16, QChar(u'0'));
    } while (find(id) != nullptr);
    return id;
}

Status SnapshotIndex::checkName(const QString &name, const QString &except) const
{
    if (!isUsableName(name)) {
        return fail(ErrorCode::Usage, i18n("A snapshot needs a name of at most %1 characters, without spaces at the ends.", MaxNameLength));
    }
    const bool taken = std::ranges::any_of(snapshots, [&](const Snapshot &snapshot) {
        return snapshot.id != except && snapshot.name.compare(name, Qt::CaseInsensitive) == 0;
    });
    if (taken) {
        return fail(ErrorCode::Usage, i18n("There is already a snapshot \"%1\".", name));
    }
    return {};
}

Status SnapshotIndex::checkDescription(const QString &description)
{
    if (!isUsableDescription(description)) {
        return fail(ErrorCode::Usage, i18n("The description can have at most %1 characters, and no control characters.", MaxDescriptionLength));
    }
    return {};
}

void SnapshotIndex::append(Snapshot snapshot)
{
    snapshot.parent = current;
    current = snapshot.id;
    snapshots.append(std::move(snapshot));
}

void SnapshotIndex::remove(const QString &id)
{
    const auto found = std::ranges::find(snapshots, id, &Snapshot::id);
    if (found == snapshots.end()) {
        return;
    }
    // @p id can be the one inside the list, so the list changes last.
    const QString parent = found->parent;
    if (current == id) {
        current = parent;
    }
    for (Snapshot &snapshot : snapshots) {
        if (snapshot.parent == id) {
            snapshot.parent = parent;
        }
    }
    snapshots.erase(found);
}

} // namespace PlasmaVm
