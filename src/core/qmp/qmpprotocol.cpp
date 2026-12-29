// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "qmp/qmpprotocol.h"

#include <QJsonDocument>

#include <cmath>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

bool QmpFramer::feed(QByteArrayView data)
{
    if (m_failed) {
        return false;
    }
    m_buffer.append(data);
    // The limit applies to one unfinished message. Complete messages waiting in the
    // buffer are bounded by what the caller reads before feeding more.
    const qsizetype lineEnd = m_buffer.indexOf('\n', m_scanned);
    if (lineEnd < 0 && m_buffer.size() > MaxMessageBytes) {
        m_failed = true;
        m_buffer.clear();
        m_scanned = 0;
        return false;
    }
    return true;
}

std::optional<QByteArray> QmpFramer::next()
{
    while (!m_failed) {
        const qsizetype lineEnd = m_buffer.indexOf('\n', m_scanned);
        if (lineEnd < 0) {
            m_scanned = m_buffer.size();
            return std::nullopt;
        }
        if (lineEnd > MaxMessageBytes) {
            m_failed = true;
            m_buffer.clear();
            m_scanned = 0;
            return std::nullopt;
        }
        QByteArray line = m_buffer.left(lineEnd);
        m_buffer.remove(0, lineEnd + 1);
        m_scanned = 0;
        if (line.endsWith('\r')) {
            line.chop(1);
        }
        if (!line.trimmed().isEmpty()) {
            return line;
        }
    }
    return std::nullopt;
}

namespace
{

std::optional<qint64> readId(const QJsonObject &object)
{
    const QJsonValue id = object.value("id"_L1);
    if (!id.isDouble()) {
        return std::nullopt;
    }
    const double number = id.toDouble();
    constexpr double ExactLimit = 9007199254740992.0;
    if (!std::isfinite(number) || std::floor(number) != number || number < 0 || number > ExactLimit) {
        return std::nullopt;
    }
    return id.toInteger();
}

} // namespace

QmpMessage QmpMessage::parse(const QByteArray &line)
{
    QmpMessage message;
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(line, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        return message;
    }
    const QJsonObject object = document.object();

    if (object.contains("QMP"_L1)) {
        const QJsonObject qemu = object.value("QMP"_L1).toObject().value("version"_L1).toObject().value("qemu"_L1).toObject();
        const QJsonValue major = qemu.value("major"_L1);
        const QJsonValue minor = qemu.value("minor"_L1);
        const QJsonValue micro = qemu.value("micro"_L1);
        if (!major.isDouble() || !minor.isDouble() || !micro.isDouble()) {
            return message;
        }
        const int majorNumber = major.toInt(-1);
        const int minorNumber = minor.toInt(-1);
        const int microNumber = micro.toInt(-1);
        if (majorNumber < 0 || minorNumber < 0 || microNumber < 0) {
            return message;
        }
        message.kind = Kind::Greeting;
        message.qemuVersion = QVersionNumber(majorNumber, minorNumber, microNumber);
        return message;
    }
    if (object.contains("return"_L1)) {
        message.kind = Kind::Return;
        message.id = readId(object);
        message.returnValue = object.value("return"_L1);
        return message;
    }
    if (object.contains("error"_L1)) {
        const QJsonValue error = object.value("error"_L1);
        if (!error.isObject()) {
            return message;
        }
        const QJsonObject errorObject = error.toObject();
        const QJsonValue errorClass = errorObject.value("class"_L1);
        const QJsonValue description = errorObject.value("desc"_L1);
        if (!errorClass.isString() || !description.isString()) {
            return message;
        }
        message.kind = Kind::Error;
        message.id = readId(object);
        message.errorClass = errorClass.toString();
        message.errorDescription = description.toString();
        return message;
    }
    if (object.contains("event"_L1)) {
        const QJsonValue name = object.value("event"_L1);
        if (!name.isString() || name.toString().isEmpty()) {
            return message;
        }
        message.kind = Kind::Event;
        message.eventName = name.toString();
        message.eventData = object.value("data"_L1).toObject();
        return message;
    }
    return message;
}

QByteArray encodeQmpCommand(const QString &name, const QJsonObject &arguments, qint64 id)
{
    QJsonObject command{{u"execute"_s, name}, {u"id"_s, id}};
    if (!arguments.isEmpty()) {
        command.insert(u"arguments"_s, arguments);
    }
    return QJsonDocument(command).toJson(QJsonDocument::Compact) + "\r\n";
}

} // namespace PlasmaVm
