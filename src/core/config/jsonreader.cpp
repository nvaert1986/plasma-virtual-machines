// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config/jsonreader.h"

#include <KLocalizedString>

#include <cmath>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

QString ConfigIssue::text() const
{
    return path + u": "_s + message;
}

QStringList issueTexts(const QList<ConfigIssue> &issues)
{
    QStringList texts;
    texts.reserve(issues.size());
    for (const ConfigIssue &issue : issues) {
        texts.append(issue.text());
    }
    return texts;
}

JsonObjectReader::JsonObjectReader(QJsonObject object, QString path, QList<ConfigIssue> *issues)
    : m_object(std::move(object))
    , m_path(std::move(path))
    , m_issues(issues)
{
}

QString JsonObjectReader::path() const
{
    return m_path;
}

QString JsonObjectReader::childPath(QLatin1StringView key) const
{
    return m_path + u'.' + QString(key);
}

void JsonObjectReader::addIssue(QLatin1StringView key, const QString &message)
{
    m_issues->append(ConfigIssue{childPath(key), message});
}

std::optional<QString> JsonObjectReader::readString(QLatin1StringView key, bool required)
{
    m_known.insert(QString(key));
    const QJsonValue value = m_object.value(key);
    if (value.isUndefined()) {
        if (required) {
            addIssue(key, i18n("is missing"));
        }
        return std::nullopt;
    }
    if (!value.isString()) {
        addIssue(key, i18n("must be a string"));
        return std::nullopt;
    }
    return value.toString();
}

std::optional<qint64> JsonObjectReader::readInteger(QLatin1StringView key, qint64 minimum, qint64 maximum, bool required)
{
    m_known.insert(QString(key));
    const QJsonValue value = m_object.value(key);
    if (value.isUndefined()) {
        if (required) {
            addIssue(key, i18n("is missing"));
        }
        return std::nullopt;
    }
    if (!value.isDouble()) {
        addIssue(key, i18n("must be a whole number"));
        return std::nullopt;
    }
    // Largest magnitude a double represents exactly as an integer.
    constexpr double ExactLimit = 9007199254740992.0;
    const double number = value.toDouble();
    if (!std::isfinite(number) || std::floor(number) != number || number < -ExactLimit || number > ExactLimit) {
        addIssue(key, i18n("must be a whole number"));
        return std::nullopt;
    }
    const qint64 integer = value.toInteger();
    if (integer < minimum || integer > maximum) {
        addIssue(key, i18n("must be between %1 and %2", minimum, maximum));
        return std::nullopt;
    }
    return integer;
}

std::optional<bool> JsonObjectReader::readBool(QLatin1StringView key, bool required)
{
    m_known.insert(QString(key));
    const QJsonValue value = m_object.value(key);
    if (value.isUndefined()) {
        if (required) {
            addIssue(key, i18n("is missing"));
        }
        return std::nullopt;
    }
    if (!value.isBool()) {
        addIssue(key, i18n("must be true or false"));
        return std::nullopt;
    }
    return value.toBool();
}

std::optional<QJsonObject> JsonObjectReader::readObject(QLatin1StringView key, bool required)
{
    m_known.insert(QString(key));
    const QJsonValue value = m_object.value(key);
    if (value.isUndefined()) {
        if (required) {
            addIssue(key, i18n("is missing"));
        }
        return std::nullopt;
    }
    if (!value.isObject()) {
        addIssue(key, i18n("must be an object"));
        return std::nullopt;
    }
    return value.toObject();
}

std::optional<QJsonArray> JsonObjectReader::readArray(QLatin1StringView key, qsizetype maximumItems, bool required)
{
    m_known.insert(QString(key));
    const QJsonValue value = m_object.value(key);
    if (value.isUndefined()) {
        if (required) {
            addIssue(key, i18n("is missing"));
        }
        return std::nullopt;
    }
    if (!value.isArray()) {
        addIssue(key, i18n("must be a list"));
        return std::nullopt;
    }
    QJsonArray array = value.toArray();
    if (array.size() > maximumItems) {
        addIssue(key, i18n("has more than %1 entries", maximumItems));
        return std::nullopt;
    }
    return array;
}

void JsonObjectReader::finish()
{
    for (auto it = m_object.constBegin(); it != m_object.constEnd(); ++it) {
        if (!m_known.contains(it.key())) {
            m_issues->append(ConfigIssue{m_path + u'.' + it.key(), i18n("is not a known setting")});
        }
    }
}

} // namespace PlasmaVm
