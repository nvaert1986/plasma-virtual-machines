// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "vmlistmodel.h"

#include <KIconUtils>
#include <KLocalizedString>

#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QPixmap>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

/// Themes turn a selected icon white, also on the pale selection of a list without focus.
/// The normal picture is readable on both.
QIcon readableWhenSelected(const QIcon &icon)
{
    constexpr int Size = 32;
    const QPixmap normal = icon.pixmap(QSize(Size, Size), qGuiApp->devicePixelRatio());
    QIcon result;
    for (const QIcon::Mode mode : {QIcon::Normal, QIcon::Selected}) {
        result.addPixmap(normal, mode);
    }
    return result;
}

bool mayListen(const VmEntry &entry)
{
    return entry.vm.config && entry.vm.config->sound.microphone;
}

/// NET-29.
bool isCaptured(const VmEntry &entry)
{
    return entry.status && std::ranges::any_of(entry.status->captures, [](const Capture::State &capture) {
               return capture.ended.isEmpty();
           });
}

} // namespace

bool isTemplate(const VmEntry &entry)
{
    return entry.vm.config && entry.vm.config->isTemplate;
}

QString stateText(const VmEntry &entry)
{
    if (!entry.vm.usable()) {
        return i18nc("state of a virtual machine", "Not usable");
    }
    if (isTemplate(entry)) {
        return i18nc("instead of the state of a virtual machine", "Template");
    }
    if (!entry.status) {
        return i18nc("state of a virtual machine", "Unknown");
    }
    if (entry.status->isInstalling()) {
        return entry.status->state == VmState::Stopped ? i18nc("state of a virtual machine", "Off, not installed yet")
                                                       : i18nc("state of a virtual machine", "Installing itself");
    }
    switch (entry.status->state) {
    case VmState::Stopped:
        return i18nc("state of a virtual machine", "Off");
    case VmState::Starting:
        return i18nc("state of a virtual machine", "Starting");
    case VmState::Running:
        return entry.status->throwaway ? i18nc("state of a virtual machine", "Running, keeps nothing") : i18nc("state of a virtual machine", "Running");
    case VmState::Paused:
        return entry.status->throwaway ? i18nc("state of a virtual machine", "Paused, keeps nothing") : i18nc("state of a virtual machine", "Paused");
    case VmState::Stopping:
        return i18nc("state of a virtual machine", "Shutting down");
    }
    return {};
}

QString stateIcon(const VmEntry &entry)
{
    if (!entry.vm.usable() || !entry.status) {
        return u"dialog-warning"_s;
    }
    if (isTemplate(entry)) {
        return u"document-duplicate"_s;
    }
    switch (entry.status->state) {
    case VmState::Running:
        return u"media-playback-start"_s;
    case VmState::Paused:
        return u"media-playback-pause"_s;
    case VmState::Starting:
    case VmState::Stopping:
        return u"view-refresh"_s;
    case VmState::Stopped:
        break;
    }
    return u"computer"_s;
}

QString displayName(const VmEntry &entry)
{
    return entry.vm.config ? entry.vm.config->name : QFileInfo(entry.vm.folder).fileName();
}

QString problemText(const VmEntry &entry)
{
    if (entry.vm.error) {
        return entry.vm.error->fullText();
    }
    if (entry.vm.duplicateUuid) {
        return i18n(
            "Another virtual machine has the same identity, so this is probably a copy of it. A copy needs an identity of its own before it can be used.");
    }
    if (entry.vm.duplicateName) {
        return i18n("Another virtual machine has the same name. Rename one of the two.");
    }
    if (entry.statusError) {
        return entry.statusError->fullText();
    }
    return {};
}

VmListModel::VmListModel(QObject *parent)
    : QAbstractItemModel(parent)
{
}

QString VmListModel::groupPath(const QString &name)
{
    return u"group:"_s + name;
}

QStringList VmListModel::layoutKey() const
{
    QStringList result;
    for (const Group &group : m_groups) {
        result.append(groupPath(group.name));
        for (const qsizetype member : group.members) {
            result.append(m_entries.at(member).vm.folder);
        }
    }
    // So that the last group and what follows it are not confused.
    result.append(QString());
    for (const qsizetype entry : m_loose) {
        result.append(m_entries.at(entry).vm.folder);
    }
    for (const LocationProblem &problem : m_locations) {
        result.append(problem.location);
    }
    return result;
}

void VmListModel::setSnapshot(const VmSnapshot &snapshot)
{
    VmListModel next;
    next.m_entries = snapshot.entries;
    next.m_locations = snapshot.problems;
    const QStringList names = snapshot.groups.names();
    for (const QString &name : names) {
        next.m_groups.append(Group{name, {}});
    }
    for (qsizetype i = 0; i < next.m_entries.size(); ++i) {
        const std::optional<VmConfig> &config = next.m_entries.at(i).vm.config;
        const qsizetype group = config ? names.indexOf(snapshot.groups.groupOf(config->uuid)) : -1;
        (group < 0 ? next.m_loose : next.m_groups[group].members).append(i);
    }
    // Templates come after what can be started (TPL-1).
    const auto templatesLast = [&next](QList<qsizetype> &places) {
        std::ranges::stable_partition(places, [&next](qsizetype place) {
            return !isTemplate(next.m_entries.at(place));
        });
    };
    templatesLast(next.m_loose);
    for (Group &group : next.m_groups) {
        templatesLast(group.members);
    }
    // Groups of VMs that are not there now, such as those on another drive.
    next.m_groups.removeIf([](const Group &group) {
        return group.members.isEmpty();
    });

    const bool sameRows = layoutKey() == next.layoutKey();
    if (!sameRows) {
        beginResetModel();
    }
    m_entries = std::move(next.m_entries);
    m_groups = std::move(next.m_groups);
    m_loose = std::move(next.m_loose);
    m_locations = std::move(next.m_locations);
    if (!sameRows) {
        endResetModel();
    } else {
        tellAllChanged({});
    }
}

void VmListModel::tellAllChanged(const QList<int> &roles)
{
    if (rowCount() == 0) {
        return;
    }
    Q_EMIT dataChanged(index(0, 0), index(rowCount() - 1, 0), roles);
    for (int row = 0; row < m_groups.size(); ++row) {
        const QModelIndex group = index(row, 0);
        Q_EMIT dataChanged(index(0, 0, group), index(rowCount(group) - 1, 0, group), roles);
    }
}

void VmListModel::setBusy(const QString &folder, const QString &text)
{
    if (text.isEmpty()) {
        m_busy.remove(folder);
    } else {
        m_busy.insert(folder, text);
    }
    if (const QModelIndex changed = indexOf(folder); changed.isValid()) {
        Q_EMIT dataChanged(changed, changed);
    }
}

void VmListModel::setSystemNames(const QHash<QString, QString> &names)
{
    m_systemNames = names;
    tellAllChanged({Qt::DisplayRole});
}

QString VmListModel::systemName(const QString &id) const
{
    return m_systemNames.value(id, id);
}

// The number in an index is 0 for the first level, and otherwise the row of the group plus one.

QModelIndex VmListModel::index(int row, int column, const QModelIndex &parent) const
{
    if (column != 0 || row < 0 || row >= rowCount(parent)) {
        return {};
    }
    return createIndex(row, column, parent.isValid() ? static_cast<quintptr>(parent.row()) + 1 : 0);
}

QModelIndex VmListModel::parent(const QModelIndex &index) const
{
    return index.isValid() && index.internalId() != 0 ? createIndex(static_cast<int>(index.internalId()) - 1, 0, quintptr{0}) : QModelIndex();
}

int VmListModel::columnCount(const QModelIndex &parent) const
{
    Q_UNUSED(parent)
    return 1;
}

int VmListModel::rowCount(const QModelIndex &parent) const
{
    if (!parent.isValid()) {
        return static_cast<int>(m_groups.size() + m_loose.size() + m_locations.size());
    }
    const Group *group = groupAt(parent);
    return group == nullptr ? 0 : static_cast<int>(group->members.size());
}

QModelIndex VmListModel::indexOf(const QString &path) const
{
    if (path.isEmpty()) {
        return {};
    }
    for (int row = 0; row < rowCount(); ++row) {
        const QModelIndex top = index(row, 0);
        if (top.data(PathRole).toString() == path) {
            return top;
        }
        for (int child = 0; child < rowCount(top); ++child) {
            if (const QModelIndex member = index(child, 0, top); member.data(PathRole).toString() == path) {
                return member;
            }
        }
    }
    return {};
}

const VmListModel::Group *VmListModel::groupAt(const QModelIndex &index) const
{
    return index.isValid() && index.internalId() == 0 && index.row() < m_groups.size() ? &m_groups.at(index.row()) : nullptr;
}

QList<const VmEntry *> VmListModel::membersOf(const Group &group) const
{
    QList<const VmEntry *> result;
    for (const qsizetype member : group.members) {
        result.append(&m_entries.at(member));
    }
    return result;
}

const VmEntry *VmListModel::entryAt(const QModelIndex &index) const
{
    if (!index.isValid()) {
        return nullptr;
    }
    if (index.internalId() != 0) {
        const QList<qsizetype> &members = m_groups.at(static_cast<qsizetype>(index.internalId()) - 1).members;
        return &m_entries.at(members.at(index.row()));
    }
    const qsizetype row = index.row() - m_groups.size();
    return row >= 0 && row < m_loose.size() ? &m_entries.at(m_loose.at(row)) : nullptr;
}

const LocationProblem *VmListModel::locationAt(const QModelIndex &index) const
{
    const qsizetype row = index.row() - m_groups.size() - m_loose.size();
    return index.isValid() && index.internalId() == 0 && row >= 0 && row < m_locations.size() ? &m_locations.at(row) : nullptr;
}

QVariant VmListModel::groupData(const Group &group, int role) const
{
    switch (role) {
    case Qt::DisplayRole: {
        const QList<const VmEntry *> members = membersOf(group);
        const auto running = std::ranges::count_if(members, [](const VmEntry *entry) {
            return entry->state() != VmState::Stopped;
        });
        return QString(group.name + u'\n'
                       + i18ncp("how many virtual machines of a group run", "%2 of one running", "%2 of %1 running", members.size(), running));
    }
    case Qt::DecorationRole:
        return QIcon::fromTheme(u"folder"_s);
    case PathRole:
        return groupPath(group.name);
    case IsLocationRole:
        return false;
    default:
        return {};
    }
}

QVariant VmListModel::data(const QModelIndex &index, int role) const
{
    if (const Group *group = groupAt(index)) {
        return groupData(*group, role);
    }
    if (const LocationProblem *problem = locationAt(index)) {
        switch (role) {
        case Qt::DisplayRole:
            return QString(QFileInfo(problem->location).fileName() + u'\n' + i18n("Location cannot be read"));
        case Qt::DecorationRole:
            return QIcon::fromTheme(u"dialog-warning"_s);
        case Qt::ToolTipRole:
            return problem->message;
        case PathRole:
            return problem->location;
        case IsLocationRole:
            return true;
        default:
            return {};
        }
    }
    const VmEntry *entry = entryAt(index);
    if (entry == nullptr) {
        return {};
    }
    switch (role) {
    case Qt::DisplayRole: {
        const QString known = isCaptured(*entry) ? i18nc("state of a virtual machine", "%1, traffic is captured", stateText(*entry)) : stateText(*entry);
        const QString state = m_busy.value(entry->vm.folder, known);
        const QString system = entry->vm.config ? systemName(entry->vm.config->os) : QString();
        const QString second = system.isEmpty() ? state : i18nc("operating system, state", "%1, %2", system, state);
        return QString(displayName(*entry) + u'\n' + second);
    }
    case Qt::DecorationRole: {
        const QIcon icon = QIcon::fromTheme(stateIcon(*entry), QIcon::fromTheme(u"computer"_s));
        // SND-8.
        return readableWhenSelected(mayListen(*entry) ? KIconUtils::addOverlay(icon, QIcon::fromTheme(u"audio-input-microphone"_s), Qt::BottomRightCorner)
                                                      : icon);
    }
    case Qt::ToolTipRole: {
        const QString problem = problemText(*entry);
        const QString text = problem.isEmpty() ? entry->vm.folder : problem;
        return mayListen(*entry) ? QString(text + u'\n' + i18n("May use the microphone while it runs")) : text;
    }
    case PathRole:
        return entry->vm.folder;
    case IsLocationRole:
        return false;
    default:
        return {};
    }
}

} // namespace PlasmaVm
