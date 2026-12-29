// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/runningconfig.h"

#include "config/hardware.h"
#include "config/jsonreader.h"
#include "util/fileio.h"

#include <KLocalizedString>

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr int RunningVersion = 1;

Error damaged(const QStringList &details)
{
    return Error{ErrorCode::InvalidConfig, i18n("The description of the hardware of a running virtual machine is damaged."), details};
}

} // namespace

QByteArray RunningConfig::toJson() const
{
    QJsonArray moduleArray;
    for (const MemoryModule &module : modules) {
        moduleArray.append(QJsonObject{{u"id"_s, module.id}, {u"sizeMiB"_s, module.sizeMiB}, {u"node"_s, module.node}});
    }
    const QJsonObject root{
        {u"version"_s, RunningVersion},
        {u"config"_s, QJsonDocument::fromJson(config.toJson()).object()},
        {u"modules"_s, moduleArray},
        {u"sharedMemory"_s, sharedMemory},
    };
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

Result<RunningConfig> RunningConfig::fromJson(const QByteArray &data)
{
    const QJsonDocument document = QJsonDocument::fromJson(data);
    if (!document.isObject()) {
        return fail(damaged({}));
    }
    QList<ConfigIssue> issues;
    JsonObjectReader reader(document.object(), u"$"_s, &issues);
    (void)reader.readInteger("version"_L1, RunningVersion, RunningVersion);
    const QJsonObject stored = reader.readObject("config"_L1).value_or(QJsonObject());
    const QJsonArray moduleArray = reader.readArray("modules"_L1, Limits::MemorySlots).value_or(QJsonArray());
    const std::optional<bool> sharedMemory = reader.readBool("sharedMemory"_L1, false);
    reader.finish();

    RunningConfig running;
    static const QRegularExpression idExpression(u"^dimm[0-9]{1,3}\\z"_s);
    QSet<QString> ids;
    qint64 added = 0;
    for (qsizetype i = 0; i < moduleArray.size(); ++i) {
        const QString path = u"$.modules[%1]"_s.arg(i);
        if (!moduleArray.at(i).isObject()) {
            issues.append(ConfigIssue{path, i18n("must be an object")});
            continue;
        }
        JsonObjectReader item(moduleArray.at(i).toObject(), path, &issues);
        MemoryModule module;
        module.id = item.readString("id"_L1).value_or(QString());
        module.sizeMiB = item.readInteger("sizeMiB"_L1, 1, Limits::MaxMemoryMiB).value_or(0);
        module.node = static_cast<int>(item.readInteger("node"_L1, 0, Limits::MaxSockets - 1).value_or(0));
        item.finish();
        if (!idExpression.match(module.id).hasMatch() || ids.contains(module.id)) {
            issues.append(ConfigIssue{path + u".id"_s, i18n("is not a usable name")});
        }
        ids.insert(module.id);
        added += module.sizeMiB;
        running.modules.append(module);
    }
    if (!issues.isEmpty()) {
        return fail(damaged(issueTexts(issues)));
    }
    Result<VmConfig> config = VmConfig::fromJson(QJsonDocument(stored).toJson());
    if (!config) {
        return fail(config.error());
    }
    if (added > 0 && (config->memory.maximumMiB == 0 || config->memory.sizeMiB - added < Limits::MinMemoryMiB)) {
        return fail(damaged({i18n("The added memory does not fit the memory of the virtual machine.")}));
    }
    running.config = std::move(*config);
    running.sharedMemory = sharedMemory.value_or(Hardware::needsSharedMemory(running.config));
    return running;
}

QString RunningConfig::filePath(const QString &dir)
{
    return QDir(dir).filePath(u"running.json"_s);
}

Result<RunningConfig> RunningConfig::load(const QString &dir)
{
    const Result<QByteArray> data = readFileLimited(filePath(dir), 2 * MaxConfigBytes);
    if (!data) {
        return fail(data.error());
    }
    return fromJson(*data);
}

Status RunningConfig::save(const QString &dir) const
{
    return writeFileAtomic(filePath(dir), toJson());
}

} // namespace PlasmaVm
