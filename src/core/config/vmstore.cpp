// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config/vmstore.h"

#include "util/fileio.h"

#include <KLocalizedString>

#include <QDir>
#include <QFileInfo>

using namespace Qt::StringLiterals;

namespace PlasmaVm::VmStore
{

namespace
{

Status writeConfig(const QString &folder, const VmConfig &config)
{
    const QByteArray data = config.toJson();
    if (data.size() > MaxConfigBytes) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration is larger than the allowed %1 bytes. Nothing was saved.", MaxConfigBytes));
    }
    return writeFileAtomic(configPath(folder), data);
}

} // namespace

QString configPath(const QString &folder)
{
    return QDir(folder).filePath(QString(ConfigFileName));
}

Result<VmConfig> load(const QString &folder)
{
    const Result<QByteArray> data = readFileLimited(configPath(folder), MaxConfigBytes);
    if (!data) {
        return fail(data.error());
    }
    return VmConfig::fromJson(*data);
}

Status create(const QString &folder, const VmConfig &config)
{
    if (const Status valid = config.check(); !valid) {
        return valid;
    }
    if (QFileInfo::exists(configPath(folder))) {
        return fail(ErrorCode::WrongState, i18n("%1 already contains a virtual machine.", folder));
    }
    const QDir dir(folder);
    if (!dir.mkpath(QString(DisksDirName)) || !dir.mkpath(QString(LogsDirName))) {
        return fail(ErrorCode::Io, i18n("Cannot create the folder %1. Check that the location exists and is writable.", folder));
    }
    const Result<FolderLock> lock = FolderLock::acquire(folder);
    if (!lock) {
        return fail(lock.error());
    }
    return writeConfig(folder, config);
}

Status save(const QString &folder, VmConfig &config)
{
    const Result<FolderLock> lock = FolderLock::acquire(folder);
    if (!lock) {
        return fail(lock.error());
    }
    // What a template is made of stays as it is (TPL-1). What only describes it can change.
    if (config.isTemplate) {
        if (const Result<VmConfig> present = load(folder); present && present->isTemplate) {
            VmConfig allowed = config;
            allowed.name = present->name;
            allowed.description = present->description;
            allowed.lifecycle.isProtected = present->lifecycle.isProtected;
            allowed.input.keyboardLayout = present->input.keyboardLayout;
            if (allowed != *present) {
                return fail(ErrorCode::WrongState,
                            i18n("%1 is a template, whose settings do not change. Turn it back into a virtual machine first.", present->name));
            }
        }
    }
    return saveLocked(folder, config);
}

Status saveLocked(const QString &folder, VmConfig &config)
{
    if (const Status valid = config.check(); !valid) {
        return valid;
    }
    const Result<VmConfig> onDisk = load(folder);
    if (!onDisk) {
        return fail(onDisk.error());
    }
    if (onDisk->uuid != config.uuid) {
        return fail(ErrorCode::WrongState, i18n("%1 now holds a different virtual machine.", folder));
    }
    if (onDisk->revision != config.revision) {
        return fail(ErrorCode::WrongState, i18n("The virtual machine %1 was changed by another program in the meantime. Nothing was saved.", config.name));
    }
    VmConfig next = config;
    next.revision = config.revision + 1;
    if (const Status kept = keepOldFormat(folder); !kept) {
        return kept;
    }
    if (const Status written = writeConfig(folder, next); !written) {
        return written;
    }
    config.revision = next.revision;
    return {};
}

Status keepOldFormat(const QString &folder)
{
    const Result<QByteArray> data = readFileLimited(configPath(folder), MaxConfigBytes);
    if (!data) {
        return fail(data.error());
    }
    const Result<int> version = VmConfig::storedFormatVersion(*data);
    if (!version) {
        return fail(version.error());
    }
    const QString backup = configPath(folder) + u".v%1.bak"_s.arg(*version);
    if (*version >= CurrentFormatVersion || QFileInfo::exists(backup)) {
        return {};
    }
    return writeFileAtomic(backup, *data);
}

QString resolvePath(const QString &folder, const QString &storedPath)
{
    if (isAbsolutePath(storedPath)) {
        return QDir::cleanPath(storedPath);
    }
    return QDir::cleanPath(folder + u'/' + storedPath);
}

bool isInsideFolder(const QString &folder, const QString &absolutePath)
{
    const QString base = QDir::cleanPath(QDir(folder).absolutePath());
    const QString path = QDir::cleanPath(absolutePath);
    return path.startsWith(base + u'/');
}

bool mayDelete(const QString &folder, const QString &absolutePath)
{
    const QString base = QFileInfo(folder).canonicalFilePath();
    const QString parent = QFileInfo(QFileInfo(absolutePath).absolutePath()).canonicalFilePath();
    return isInsideFolder(folder, absolutePath) && !base.isEmpty() && (parent == base || parent.startsWith(base + u'/'));
}

QString storablePath(const QString &folder, const QString &absolutePath)
{
    QString path = QDir::cleanPath(absolutePath);
    if (isInsideFolder(folder, path)) {
        return QDir(QDir::cleanPath(QDir(folder).absolutePath())).relativeFilePath(path);
    }
    return path;
}

} // namespace PlasmaVm::VmStore
