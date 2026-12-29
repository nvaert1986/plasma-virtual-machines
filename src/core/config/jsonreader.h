// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

#include <optional>

namespace PlasmaVm
{

/// One problem found in a JSON document, with the JSON path it applies to.
struct ConfigIssue {
    QString path;
    QString message;

    [[nodiscard]] QString text() const;
};

[[nodiscard]] QStringList issueTexts(const QList<ConfigIssue> &issues);

/// Strict reader for one JSON object.
///
/// Every read records the key as known and reports a wrong type or a value out of
/// range as an issue. finish() then reports every key that was never read, so unknown
/// keys cannot slip through.
class JsonObjectReader
{
public:
    JsonObjectReader(QJsonObject object, QString path, QList<ConfigIssue> *issues);

    [[nodiscard]] QString path() const;
    [[nodiscard]] QString childPath(QLatin1StringView key) const;

    std::optional<QString> readString(QLatin1StringView key, bool required = true);
    std::optional<qint64> readInteger(QLatin1StringView key, qint64 minimum, qint64 maximum, bool required = true);
    std::optional<bool> readBool(QLatin1StringView key, bool required = true);
    std::optional<QJsonObject> readObject(QLatin1StringView key, bool required = true);
    std::optional<QJsonArray> readArray(QLatin1StringView key, qsizetype maximumItems, bool required = true);

    /// Reports an issue on a key of this object.
    void addIssue(QLatin1StringView key, const QString &message);

    /// Reports all keys that were not read.
    void finish();

private:
    QJsonObject m_object;
    QString m_path;
    QList<ConfigIssue> *m_issues;
    QSet<QString> m_known;
};

} // namespace PlasmaVm
