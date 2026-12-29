// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "registry/groups.h"

#include "config/jsonreader.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr int FileVersion = 1;
constexpr qint64 MaxFileBytes = 4LL * 1024 * 1024;
constexpr qsizetype MaxMembers = 10000;
constexpr int MaxPosition = 100000;

Error badFile(const QStringList &details)
{
    return Error{ErrorCode::InvalidConfig, i18n("The file %1 is not valid.", Groups::filePath()), details};
}

Error noSuchGroup(const QString &name)
{
    return Error{ErrorCode::NotFound, i18n("There is no group \"%1\".", name), {}};
}

} // namespace

QString Groups::filePath()
{
    return QDir(Paths::configDir()).filePath(u"groups.json"_s);
}

bool Groups::isName(const QString &name)
{
    return !name.isEmpty() && name.size() <= MaxNameLength && name == name.trimmed() && !containsControlCharacters(name) && name.isValidUtf16();
}

Result<Groups> Groups::load()
{
    if (!QFileInfo::exists(filePath())) {
        return Groups();
    }
    const Result<QByteArray> data = readFileLimited(filePath(), MaxFileBytes);
    return data ? fromJson(*data) : fail(data.error());
}

Result<Groups> Groups::fromJson(const QByteArray &data)
{
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(data, &parseError);
    if (data.size() > MaxFileBytes || parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return fail(badFile({parseError.errorString()}));
    }
    const QJsonObject root = document.object();
    const QJsonObject groups = root.value("groups"_L1).toObject();
    if (root.value("version"_L1).toInt() != FileVersion || groups.size() > MaxGroups) {
        return fail(badFile({}));
    }
    Groups result;
    for (auto it = groups.begin(); it != groups.end(); ++it) {
        const QJsonArray members = it.value().toArray();
        if (!isName(it.key()) || !result.find(it.key()).isEmpty() || !it.value().isArray() || members.size() > MaxMembers) {
            return fail(badFile({it.key()}));
        }
        for (const auto &member : members) {
            const QUuid uuid(member.toString());
            if (uuid.isNull()) {
                return fail(badFile({it.key()}));
            }
            result.m_groups.insert(uuid, it.key());
        }
    }
    // Of its own, so that an application from before this reads the groups as they are.
    const QJsonObject steps = root.value("steps"_L1).toObject();
    if (steps.size() > MaxGroups * MaxMembers) {
        return fail(badFile({}));
    }
    for (auto it = steps.begin(); it != steps.end(); ++it) {
        const QJsonObject object = it.value().toObject();
        const GroupStep step{object.value("position"_L1).toInt(), object.value("waitSec"_L1).toInt(), object.value("waitForAgent"_L1).toBool()};
        const QUuid uuid(it.key());
        if (step.position < 0 || step.position > MaxPosition || step.waitSec < 0 || step.waitSec > GroupStep::MaxWaitSec) {
            return fail(badFile({it.key()}));
        }
        if (result.m_groups.contains(uuid) && step != GroupStep()) {
            result.m_steps.insert(uuid, step);
        }
    }
    return result;
}

QByteArray Groups::toJson() const
{
    QMap<QString, QStringList> members;
    for (auto it = m_groups.begin(); it != m_groups.end(); ++it) {
        members[it.value()].append(Paths::uuidText(it.key()));
    }
    QJsonObject groups;
    for (auto it = members.begin(); it != members.end(); ++it) {
        it.value().sort();
        groups.insert(it.key(), QJsonArray::fromStringList(it.value()));
    }
    QJsonObject root{{u"version"_s, FileVersion}, {u"groups"_s, groups}};
    if (!m_steps.isEmpty()) {
        QJsonObject steps;
        for (const auto &[vm, step] : m_steps.asKeyValueRange()) {
            steps.insert(Paths::uuidText(vm),
                         QJsonObject{{u"position"_s, step.position}, {u"waitSec"_s, step.waitSec}, {u"waitForAgent"_s, step.waitForAgent}});
        }
        root.insert(u"steps"_s, steps);
    }
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

Status Groups::change(const std::function<Status(Groups &)> &edit)
{
    if (!QDir().mkpath(Paths::configDir())) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1.", Paths::configDir()));
    }
    const Result<FolderLock> lock = FolderLock::acquire(Paths::configDir(), 10000);
    if (!lock) {
        return fail(lock.error());
    }
    Result<Groups> groups = load();
    if (!groups) {
        return fail(groups.error());
    }
    const Groups before = *groups;
    if (const Status edited = edit(*groups); !edited) {
        return edited;
    }
    return *groups == before ? Status() : writeFileAtomic(filePath(), groups->toJson());
}

QStringList Groups::names() const
{
    QStringList names = m_groups.values();
    std::ranges::sort(names, [](const QString &a, const QString &b) {
        const int order = QString::localeAwareCompare(a, b);
        return order != 0 ? order < 0 : a < b;
    });
    names.erase(std::ranges::unique(names).begin(), names.end());
    return names;
}

QString Groups::find(const QString &name) const
{
    const auto found = std::ranges::find_if(m_groups, [&name](const QString &group) {
        return group.compare(name, Qt::CaseInsensitive) == 0;
    });
    return found == m_groups.end() ? QString() : *found;
}

QString Groups::groupOf(const QUuid &vm) const
{
    return m_groups.value(vm);
}

Status Groups::assign(const QUuid &vm, const QString &group)
{
    if (group.isEmpty()) {
        m_groups.remove(vm);
        m_steps.remove(vm);
        return {};
    }
    if (!isName(group)) {
        return fail(ErrorCode::Usage, i18n("A group has a name of 1 to %1 characters, without spaces at its ends.", MaxNameLength));
    }
    const QString present = find(group);
    if (present.isEmpty() && names().size() >= MaxGroups) {
        return fail(ErrorCode::Failure, i18n("The maximum number of groups is reached."));
    }
    if (present.isEmpty() || m_groups.value(vm) != present) {
        // The place was one in the other group.
        m_steps.remove(vm);
    }
    m_groups.insert(vm, present.isEmpty() ? group : present);
    return {};
}

Status Groups::rename(const QString &group, const QString &newName)
{
    const QString present = find(group);
    if (present.isEmpty()) {
        return fail(noSuchGroup(group));
    }
    if (!isName(newName)) {
        return fail(ErrorCode::Usage, i18n("A group has a name of 1 to %1 characters, without spaces at its ends.", MaxNameLength));
    }
    if (const QString other = find(newName); !other.isEmpty() && other != present) {
        return fail(ErrorCode::WrongState, i18n("There is already a group \"%1\".", other));
    }
    for (QString &name : m_groups) {
        if (name == present) {
            name = newName;
        }
    }
    return {};
}

Status Groups::dissolve(const QString &group)
{
    const QString present = find(group);
    if (present.isEmpty()) {
        return fail(noSuchGroup(group));
    }
    m_groups.removeIf([&present](const auto &entry) {
        return entry.value() == present;
    });
    m_steps.removeIf([this](const auto &entry) {
        return !m_groups.contains(entry.key());
    });
    return {};
}

GroupStep Groups::stepOf(const QUuid &vm) const
{
    return m_steps.value(vm);
}

Status Groups::setStep(const QUuid &vm, const GroupStep &step)
{
    if (!m_groups.contains(vm)) {
        return fail(ErrorCode::WrongState, i18n("This virtual machine is in no group."));
    }
    if (step.position < 0 || step.position > MaxPosition || step.waitSec < 0 || step.waitSec > GroupStep::MaxWaitSec) {
        return fail(ErrorCode::Usage, i18n("The time to wait is at most %1 seconds.", GroupStep::MaxWaitSec));
    }
    if (step == GroupStep()) {
        m_steps.remove(vm);
    } else {
        m_steps.insert(vm, step);
    }
    return {};
}

bool Groups::hasOrder(const QString &group) const
{
    return std::ranges::any_of(m_steps.keyBegin(), m_steps.keyEnd(), [this, &group](const QUuid &vm) {
        return m_groups.value(vm) == group;
    });
}

} // namespace PlasmaVm
