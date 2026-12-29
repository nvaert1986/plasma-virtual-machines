// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "registry/registry.h"

#include "config/jsonreader.h"
#include "config/vmstore.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr int RegistryFormatVersion = 1;
constexpr qsizetype MaxEntries = 1024;

/// Until nothing changes any more: `//.//a` first becomes `//a`, and only then `/a` (REG-10).
QString cleaned(QString path)
{
    for (QString next = QDir::cleanPath(path); next != path; next = QDir::cleanPath(path)) {
        path = next;
    }
    return path;
}

QString normalised(const QString &path)
{
    return cleaned(QDir(path).absolutePath());
}

/// Reads a list of absolute paths, reporting anything else as an issue.
QStringList readPathList(JsonObjectReader &reader, QLatin1StringView key, QList<ConfigIssue> *issues)
{
    QStringList paths;
    const std::optional<QJsonArray> array = reader.readArray(key, MaxEntries);
    if (!array) {
        return paths;
    }
    for (qsizetype i = 0; i < array->size(); ++i) {
        const QString itemPath = reader.childPath(key) + u'[' + QString::number(i) + u']';
        const QJsonValue value = array->at(i);
        if (!value.isString()) {
            issues->append(ConfigIssue{itemPath, i18n("must be a string")});
            continue;
        }
        const QString path = value.toString();
        if (path.isEmpty() || path.size() > 4096 || containsControlCharacters(path) || !isAbsolutePath(path)) {
            issues->append(ConfigIssue{itemPath, i18n("must be an absolute folder path")});
            continue;
        }
        const QString clean = cleaned(path);
        if (!paths.contains(clean)) {
            paths.append(clean);
        }
    }
    return paths;
}

void addFolder(Discovery &discovery, QSet<QString> &seen, const QString &folder)
{
    const QString clean = normalised(folder);
    if (seen.contains(clean)) {
        return;
    }
    seen.insert(clean);
    KnownVm vm;
    vm.folder = clean;
    Result<VmConfig> config = VmStore::load(clean);
    if (config) {
        vm.config = std::move(*config);
    } else {
        vm.error = config.error();
    }
    discovery.vms.append(std::move(vm));
}

} // namespace

QString Registry::defaultFilePath()
{
    return QDir(Paths::configDir()).filePath(u"registry.json"_s);
}

Result<Registry> Registry::load(const QString &filePath)
{
    if (!QFileInfo::exists(filePath)) {
        Registry registry;
        registry.m_filePath = filePath;
        registry.m_locations = {normalised(Paths::defaultLocation())};
        return registry;
    }
    const Result<QByteArray> data = readFileLimited(filePath, MaxRegistryBytes);
    if (!data) {
        return fail(data.error());
    }
    return fromJson(*data, filePath);
}

Status Registry::change(const std::function<Status(Registry &)> &edit)
{
    if (!QDir().mkpath(Paths::configDir())) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1.", Paths::configDir()));
    }
    const Result<FolderLock> lock = FolderLock::acquire(Paths::configDir(), 10000);
    if (!lock) {
        return fail(lock.error());
    }
    Result<Registry> registry = load();
    if (!registry) {
        return fail(registry.error());
    }
    if (const Status edited = edit(*registry); !edited) {
        return edited;
    }
    return registry->save();
}

Result<Registry> Registry::fromJson(const QByteArray &data, const QString &filePath)
{
    if (data.size() > MaxRegistryBytes) {
        return fail(ErrorCode::InvalidConfig, i18n("The registry file is larger than the allowed %1 bytes.", MaxRegistryBytes));
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return fail(ErrorCode::InvalidConfig, i18n("The registry file %1 is not valid JSON: %2", filePath, parseError.errorString()));
    }
    QList<ConfigIssue> issues;
    JsonObjectReader reader(document.object(), u"$"_s, &issues);
    const std::optional<qint64> version = reader.readInteger("formatVersion"_L1, 1, RegistryFormatVersion);
    Registry registry;
    registry.m_filePath = filePath;
    if (version) {
        registry.m_locations = readPathList(reader, "locations"_L1, &issues);
        registry.m_folders = readPathList(reader, "folders"_L1, &issues);
        reader.finish();
    }
    if (!issues.isEmpty()) {
        return fail(ErrorCode::InvalidConfig, i18n("The registry file %1 is not valid.", filePath), issueTexts(issues));
    }
    return registry;
}

QByteArray Registry::toJson() const
{
    const QJsonObject root{
        {u"formatVersion"_s, RegistryFormatVersion},
        {u"locations"_s, QJsonArray::fromStringList(m_locations)},
        {u"folders"_s, QJsonArray::fromStringList(m_folders)},
    };
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

Status Registry::save() const
{
    const QFileInfo info(m_filePath);
    if (!QDir().mkpath(info.absolutePath())) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1.", info.absolutePath()));
    }
    return writeFileAtomic(m_filePath, toJson());
}

QStringList Registry::locations() const
{
    return m_locations;
}

QStringList Registry::folders() const
{
    return m_folders;
}

Status Registry::addLocation(const QString &path)
{
    const QString clean = normalised(path);
    if (containsControlCharacters(clean)) {
        return fail(ErrorCode::Usage, i18n("The path contains control characters."));
    }
    if (m_locations.contains(clean)) {
        return fail(ErrorCode::WrongState, i18n("%1 is already a VM location.", clean));
    }
    if (m_locations.size() >= MaxEntries) {
        return fail(ErrorCode::Failure, i18n("The maximum number of VM locations is reached."));
    }
    m_locations.append(clean);
    return {};
}

Status Registry::removeLocation(const QString &path)
{
    const QString clean = normalised(path);
    if (m_locations.removeAll(clean) == 0) {
        return fail(ErrorCode::NotFound, i18n("%1 is not a VM location.", clean));
    }
    return {};
}

Status Registry::registerFolder(const QString &path)
{
    const QString clean = normalised(path);
    if (containsControlCharacters(clean)) {
        return fail(ErrorCode::Usage, i18n("The path contains control characters."));
    }
    if (!QFileInfo::exists(VmStore::configPath(clean))) {
        return fail(ErrorCode::NotFound, i18n("%1 does not contain a virtual machine (no vm.json).", clean));
    }
    if (m_folders.contains(clean)) {
        return fail(ErrorCode::WrongState, i18n("%1 is already registered.", clean));
    }
    if (m_folders.size() >= MaxEntries) {
        return fail(ErrorCode::Failure, i18n("The maximum number of registered folders is reached."));
    }
    m_folders.append(clean);
    return {};
}

Status Registry::unregisterFolder(const QString &path)
{
    const QString clean = normalised(path);
    if (m_folders.removeAll(clean) == 0) {
        return fail(ErrorCode::NotFound, i18n("%1 is not a registered folder.", clean));
    }
    return {};
}

Discovery Registry::discover() const
{
    Discovery discovery;
    QSet<QString> seen;

    for (const QString &location : m_locations) {
        const QDir dir(location);
        if (!dir.exists()) {
            // The default location is created on first use; its absence is not a problem.
            if (location != normalised(Paths::defaultLocation())) {
                discovery.problems.append(
                    LocationProblem{location, i18n("The folder does not exist. If it is on another disk, check that the disk is mounted.")});
            }
            continue;
        }
        if (!dir.isReadable()) {
            discovery.problems.append(LocationProblem{location, i18n("The folder cannot be read.")});
            continue;
        }
        const QStringList entries = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
        for (const QString &entry : entries) {
            const QString folder = dir.filePath(entry);
            if (QFileInfo::exists(VmStore::configPath(folder))) {
                addFolder(discovery, seen, folder);
            }
        }
    }
    for (const QString &folder : m_folders) {
        if (!QFileInfo::exists(VmStore::configPath(folder))) {
            KnownVm vm;
            vm.folder = folder;
            vm.error = Error{ErrorCode::NotFound,
                             i18n("The registered folder no longer contains a virtual machine. If it is on another disk, check that the disk is mounted."),
                             {}};
            if (!seen.contains(folder)) {
                seen.insert(folder);
                discovery.vms.append(std::move(vm));
            }
            continue;
        }
        addFolder(discovery, seen, folder);
    }

    QHash<QUuid, int> uuidCount;
    QHash<QString, int> nameCount;
    for (const KnownVm &vm : std::as_const(discovery.vms)) {
        if (vm.config) {
            ++uuidCount[vm.config->uuid];
            ++nameCount[vm.config->name.toCaseFolded()];
        }
    }
    for (KnownVm &vm : discovery.vms) {
        if (vm.config) {
            vm.duplicateUuid = uuidCount.value(vm.config->uuid) > 1;
            vm.duplicateName = nameCount.value(vm.config->name.toCaseFolded()) > 1;
        }
    }
    return discovery;
}

} // namespace PlasmaVm
