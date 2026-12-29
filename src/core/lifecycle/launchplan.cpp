// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/launchplan.h"

#include "config/jsonreader.h"
#include "util/fileio.h"

#include <KLocalizedString>

#include <QDir>
#include <QJsonDocument>
#include <QSet>

#include <limits>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr qsizetype MaxArguments = 8192;
constexpr qsizetype MaxArgumentLength = 16384;
constexpr qsizetype MaxHelpers = 64;
/// The launcher has none of these open itself.
constexpr qint64 FirstPlanFd = 50;
constexpr qint64 LastPlanFd = 200;

bool acceptableText(const QString &text)
{
    return text.size() <= MaxArgumentLength && !containsControlCharacters(text);
}

bool acceptableProgram(const QString &program)
{
    return !program.isEmpty() && isAbsolutePath(program) && acceptableText(program);
}

QStringList readStrings(JsonObjectReader &reader, QLatin1StringView key, QList<ConfigIssue> *issues)
{
    QStringList strings;
    const std::optional<QJsonArray> array = reader.readArray(key, MaxArguments);
    if (!array) {
        return strings;
    }
    for (qsizetype i = 0; i < array->size(); ++i) {
        const QJsonValue value = array->at(i);
        if (!value.isString() || !acceptableText(value.toString())) {
            issues->append(ConfigIssue{reader.childPath(key) + u'[' + QString::number(i) + u']', i18n("must be a string without control characters")});
            continue;
        }
        strings.append(value.toString());
    }
    return strings;
}

} // namespace

QString LaunchPlan::filePath(const QString &runtimeDir)
{
    return QDir(runtimeDir).filePath(u"launch.json"_s);
}

Result<LaunchPlan> LaunchPlan::load(const QString &runtimeDir)
{
    const Result<QByteArray> data = readFileLimited(filePath(runtimeDir), MaxPlanBytes);
    if (!data) {
        return fail(data.error());
    }
    return fromJson(*data);
}

QByteArray LaunchPlan::toJson() const
{
    QJsonArray helperArray;
    for (const HelperCommand &helper : helpers) {
        helperArray.append(QJsonObject{
            {u"name"_s, helper.name},
            {u"program"_s, helper.program},
            {u"arguments"_s, QJsonArray::fromStringList(helper.arguments)},
            {u"daemonizes"_s, helper.daemonizes},
            {u"readySocket"_s, helper.readySocket},
            {u"logFile"_s, helper.logFile},
        });
    }
    QJsonObject root{
        {u"planVersion"_s, PlanVersion},
        {u"vmUuid"_s, vmUuid.toString(QUuid::WithoutBraces)},
        {u"vmFolder"_s, vmFolder},
        {u"shutdownTimeoutSec"_s, shutdownTimeoutSec},
        {u"helpers"_s, helperArray},
        {u"qemuProgram"_s, qemuProgram},
        {u"qemuArguments"_s, QJsonArray::fromStringList(qemuArguments)},
    };
    if (!bridgePorts.isEmpty()) {
        QJsonArray portArray;
        for (const BridgePort &port : bridgePorts) {
            portArray.append(QJsonObject{{u"nic"_s, port.nicId}, {u"bridge"_s, port.bridge}, {u"tapFd"_s, port.tapFd}, {u"vhostFd"_s, port.vhostFd}});
        }
        root.insert(u"bridgeHelper"_s, bridgeHelper);
        root.insert(u"bridgePorts"_s, portArray);
    }
    if (!physicalDisks.isEmpty()) {
        QJsonArray diskArray;
        for (const PhysicalDiskFile &disk : physicalDisks) {
            diskArray.append(QJsonObject{
                {u"disk"_s, disk.diskId},
                {u"device"_s, disk.device},
                {u"readOnly"_s, disk.readOnly},
                {u"sizeBytes"_s, disk.identity.sizeBytes},
                {u"serial"_s, disk.identity.serial},
                {u"fd"_s, disk.fd},
                {u"direct"_s, disk.direct},
            });
        }
        root.insert(u"physicalDisks"_s, diskArray);
    }
    if (!cards.isEmpty()) {
        QJsonArray cardArray;
        for (const CardRequest &card : cards) {
            cardArray.append(QJsonObject{{u"card"_s, card.cardId}, {u"request"_s, card.request}});
        }
        root.insert(u"cards"_s, cardArray);
        root.insert(u"lockedMiB"_s, lockedMiB);
    }
    if (diskKeyFd >= 0) {
        root.insert(u"diskKeyFd"_s, diskKeyFd);
    }
    if (!streamProperties.isEmpty()) {
        root.insert(u"streamProperties"_s, streamProperties);
    }
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

Result<LaunchPlan> LaunchPlan::fromJson(const QByteArray &data)
{
    if (data.size() > MaxPlanBytes) {
        return fail(ErrorCode::InvalidConfig, i18n("The launch plan is larger than the allowed %1 bytes.", MaxPlanBytes));
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return fail(ErrorCode::InvalidConfig, i18n("The launch plan is not valid JSON."));
    }

    QList<ConfigIssue> issues;
    JsonObjectReader root(document.object(), u"$"_s, &issues);
    LaunchPlan plan;

    const std::optional<qint64> version = root.readInteger("planVersion"_L1, PlanVersion, PlanVersion);
    if (!version) {
        return fail(ErrorCode::InvalidConfig, i18n("The launch plan is not valid."), issueTexts(issues));
    }
    if (const std::optional<QString> text = root.readString("vmUuid"_L1)) {
        plan.vmUuid = QUuid::fromString(*text);
        if (plan.vmUuid.isNull() || plan.vmUuid.toString(QUuid::WithoutBraces) != *text) {
            root.addIssue("vmUuid"_L1, i18n("must be a UUID"));
        }
    }
    plan.vmFolder = root.readString("vmFolder"_L1).value_or(QString());
    if (!acceptableProgram(plan.vmFolder)) {
        root.addIssue("vmFolder"_L1, i18n("must be an absolute path"));
    }
    plan.shutdownTimeoutSec = static_cast<int>(root.readInteger("shutdownTimeoutSec"_L1, 1, Limits::MaxShutdownTimeoutSec).value_or(90));

    if (const std::optional<QJsonArray> helperArray = root.readArray("helpers"_L1, MaxHelpers)) {
        for (qsizetype i = 0; i < helperArray->size(); ++i) {
            const QString path = u"$.helpers["_s + QString::number(i) + u']';
            const QJsonValue value = helperArray->at(i);
            if (!value.isObject()) {
                issues.append(ConfigIssue{path, i18n("must be an object")});
                continue;
            }
            JsonObjectReader reader(value.toObject(), path, &issues);
            HelperCommand helper;
            helper.name = reader.readString("name"_L1).value_or(QString());
            helper.program = reader.readString("program"_L1).value_or(QString());
            helper.arguments = readStrings(reader, "arguments"_L1, &issues);
            helper.daemonizes = reader.readBool("daemonizes"_L1).value_or(false);
            helper.readySocket = reader.readString("readySocket"_L1).value_or(QString());
            helper.logFile = reader.readString("logFile"_L1).value_or(QString());
            reader.finish();
            if (!acceptableProgram(helper.program)) {
                reader.addIssue("program"_L1, i18n("must be an absolute path"));
            }
            if (!acceptableText(helper.name) || !acceptableText(helper.readySocket) || !acceptableText(helper.logFile)) {
                issues.append(ConfigIssue{path, i18n("contains control characters or is too long")});
            }
            plan.helpers.append(helper);
        }
    }

    QSet<qint64> numbers;
    // Not in the plan of a VM without bridges.
    if (const std::optional<QJsonArray> portArray = root.readArray("bridgePorts"_L1, Limits::MaxNics, false)) {
        plan.bridgeHelper = root.readString("bridgeHelper"_L1).value_or(QString());
        if (!acceptableProgram(plan.bridgeHelper)) {
            root.addIssue("bridgeHelper"_L1, i18n("must be an absolute path"));
        }
        for (qsizetype i = 0; i < portArray->size(); ++i) {
            const QString path = u"$.bridgePorts["_s + QString::number(i) + u']';
            if (!portArray->at(i).isObject()) {
                issues.append(ConfigIssue{path, i18n("must be an object")});
                continue;
            }
            JsonObjectReader reader(portArray->at(i).toObject(), path, &issues);
            BridgePort port;
            port.nicId = reader.readString("nic"_L1).value_or(QString());
            port.bridge = reader.readString("bridge"_L1).value_or(QString());
            port.tapFd = static_cast<int>(reader.readInteger("tapFd"_L1, FirstPlanFd, LastPlanFd).value_or(-1));
            port.vhostFd = static_cast<int>(reader.readInteger("vhostFd"_L1, -1, LastPlanFd).value_or(-1));
            reader.finish();
            if (!acceptableText(port.nicId) || !isInterfaceName(port.bridge)) {
                issues.append(ConfigIssue{path, i18n("does not name a network card and a bridge")});
            }
            // Two on one number would close the first one.
            const bool twice = numbers.contains(port.tapFd) || numbers.contains(port.vhostFd) || port.tapFd == port.vhostFd;
            if (twice || (port.vhostFd != -1 && port.vhostFd < FirstPlanFd)) {
                issues.append(ConfigIssue{path, i18n("has a file number that is not possible")});
            }
            numbers.insert(port.tapFd);
            if (port.vhostFd != -1) {
                numbers.insert(port.vhostFd);
            }
            plan.bridgePorts.append(port);
        }
    }

    // Not in the plan of a VM without whole disks.
    if (const std::optional<QJsonArray> diskArray = root.readArray("physicalDisks"_L1, Limits::MaxDisks, false)) {
        for (qsizetype i = 0; i < diskArray->size(); ++i) {
            const QString path = u"$.physicalDisks["_s + QString::number(i) + u']';
            if (!diskArray->at(i).isObject()) {
                issues.append(ConfigIssue{path, i18n("must be an object")});
                continue;
            }
            JsonObjectReader reader(diskArray->at(i).toObject(), path, &issues);
            PhysicalDiskFile disk;
            disk.diskId = reader.readString("disk"_L1).value_or(QString());
            disk.device = reader.readString("device"_L1).value_or(QString());
            disk.readOnly = reader.readBool("readOnly"_L1).value_or(true);
            disk.direct = reader.readBool("direct"_L1).value_or(false);
            disk.identity.sizeBytes = reader.readInteger("sizeBytes"_L1, 1, std::numeric_limits<qint64>::max()).value_or(0);
            disk.identity.serial = reader.readString("serial"_L1).value_or(QString());
            disk.fd = static_cast<int>(reader.readInteger("fd"_L1, FirstPlanFd, LastPlanFd).value_or(-1));
            reader.finish();
            if (!acceptableText(disk.diskId) || !acceptableText(disk.identity.serial) || !isLastingDiskName(disk.device)) {
                issues.append(ConfigIssue{path, i18n("does not name a disk")});
            }
            if (numbers.contains(disk.fd)) {
                issues.append(ConfigIssue{path, i18n("has a file number that is not possible")});
            }
            numbers.insert(disk.fd);
            plan.physicalDisks.append(disk);
        }
    }

    // Not in the plan of a VM without cards. The part with rights checks what is asked for.
    if (const std::optional<QJsonArray> cardArray = root.readArray("cards"_L1, Limits::MaxCards, false)) {
        plan.lockedMiB = root.readInteger("lockedMiB"_L1, 1, std::numeric_limits<int>::max()).value_or(0);
        for (qsizetype i = 0; i < cardArray->size(); ++i) {
            const QString path = u"$.cards["_s + QString::number(i) + u']';
            if (!cardArray->at(i).isObject()) {
                issues.append(ConfigIssue{path, i18n("must be an object")});
                continue;
            }
            JsonObjectReader reader(cardArray->at(i).toObject(), path, &issues);
            CardRequest card;
            card.cardId = reader.readString("card"_L1).value_or(QString());
            card.request = reader.readString("request"_L1).value_or(QString());
            reader.finish();
            if (!acceptableText(card.cardId) || !acceptableText(card.request) || card.cardId.isEmpty()
                || !(card.request.startsWith("card="_L1) || card.request.startsWith("part="_L1))) {
                issues.append(ConfigIssue{path, i18n("does not name a card")});
            }
            plan.cards.append(card);
        }
    }

    plan.diskKeyFd = static_cast<int>(root.readInteger("diskKeyFd"_L1, FirstPlanFd, LastPlanFd, false).value_or(-1));
    if (numbers.contains(plan.diskKeyFd)) {
        root.addIssue("diskKeyFd"_L1, i18n("has a file number that is not possible"));
    }

    plan.streamProperties = root.readString("streamProperties"_L1, false).value_or(QString());
    if (!acceptableText(plan.streamProperties)) {
        root.addIssue("streamProperties"_L1, i18n("contains control characters or is too long"));
    }

    plan.qemuProgram = root.readString("qemuProgram"_L1).value_or(QString());
    if (!acceptableProgram(plan.qemuProgram)) {
        root.addIssue("qemuProgram"_L1, i18n("must be an absolute path"));
    }
    plan.qemuArguments = readStrings(root, "qemuArguments"_L1, &issues);
    root.finish();

    if (!issues.isEmpty()) {
        return fail(ErrorCode::InvalidConfig, i18n("The launch plan is not valid."), issueTexts(issues));
    }
    return plan;
}

} // namespace PlasmaVm
