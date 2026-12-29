// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "qemu/plugcommands.h"

#include <KLocalizedString>

#include <QJsonDocument>

#include <QJsonValue>

#include <algorithm>
#include <array>

using namespace Qt::StringLiterals;

namespace PlasmaVm::PlugCommands
{

namespace
{

/// Splits at single commas; a double one stands for a comma in a value.
QStringList splitOption(const QString &text)
{
    QStringList parts;
    QString part;
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text.at(i) != u',') {
            part += text.at(i);
        } else if (i + 1 < text.size() && text.at(i + 1) == u',') {
            part += u',';
            ++i;
        } else {
            parts.append(part);
            part.clear();
        }
    }
    parts.append(part);
    return parts;
}

/// Properties that are text for QEMU, whatever they look like.
bool isAlwaysText(const QString &key)
{
    constexpr std::array Names{"id"_L1,
                               "serial"_L1,
                               "filename"_L1,
                               "node-name"_L1,
                               "file"_L1,
                               "drive"_L1,
                               "fd"_L1,
                               "vhostfd"_L1,
                               "addr"_L1,
                               "path"_L1,
                               "write-cache"_L1,
                               "port"_L1,
                               "tag"_L1,
                               "chardev"_L1};
    return std::ranges::any_of(Names, [&key](QLatin1StringView name) {
        return key == name || key.endsWith(u'.' + QString(name));
    });
}

QJsonValue typedValue(const QString &key, const QString &value)
{
    if (isAlwaysText(key)) {
        return value;
    }
    if (value == u"on"_s || value == u"off"_s) {
        return value == u"on"_s;
    }
    bool isNumber = false;
    const qint64 number = value.toLongLong(&isNumber);
    return isNumber ? QJsonValue(number) : QJsonValue(value);
}

void insertAt(QJsonObject &object, const QString &key, const QJsonValue &value)
{
    const qsizetype dot = key.indexOf(u'.');
    if (dot < 0) {
        object.insert(key, value);
        return;
    }
    const QString first = key.left(dot);
    QJsonObject inner = object.value(first).toObject();
    insertAt(inner, key.mid(dot + 1), value);
    object.insert(first, inner);
}

} // namespace

Result<QJsonObject> parseOption(const QString &text, const QString &head)
{
    QJsonObject object;
    const QStringList parts = splitOption(text);
    for (qsizetype i = 0; i < parts.size(); ++i) {
        const QString &part = parts.at(i);
        const qsizetype equals = part.indexOf(u'=');
        if (equals < 0 && i == 0 && !head.isEmpty()) {
            object.insert(head, part);
        } else if (equals > 0) {
            const QString key = part.left(equals);
            insertAt(object, key, typedValue(key, part.mid(equals + 1)));
        } else {
            return fail(ErrorCode::Failure, i18n("Internal error: \"%1\" cannot be given to a running virtual machine.", text));
        }
    }
    return object;
}

Result<QList<PlugCommand>> fromArguments(const QStringList &arguments)
{
    struct Kind {
        QLatin1StringView option;
        QLatin1StringView command;
        QLatin1StringView head;
    };
    constexpr std::array Kinds{
        Kind{"-object"_L1, "object-add"_L1, "qom-type"_L1},
        Kind{"-blockdev"_L1, "blockdev-add"_L1, "driver"_L1},
        Kind{"-netdev"_L1, "netdev_add"_L1, "type"_L1},
        Kind{"-device"_L1, "device_add"_L1, "driver"_L1},
    };
    QList<PlugCommand> commands;
    for (qsizetype i = 0; i < arguments.size(); i += 2) {
        const auto kind = std::ranges::find_if(Kinds, [&](const Kind &known) {
            return arguments.at(i) == known.option;
        });
        if (kind == Kinds.end() || i + 1 >= arguments.size()) {
            return fail(ErrorCode::Failure, i18n("Internal error: \"%1\" cannot be given to a running virtual machine.", arguments.at(i)));
        }
        // An option with parts inside parts is JSON already.
        if (arguments.at(i + 1).startsWith(u'{')) {
            const QJsonObject whole = QJsonDocument::fromJson(arguments.at(i + 1).toUtf8()).object();
            if (whole.isEmpty()) {
                return fail(ErrorCode::Failure, i18n("Internal error: \"%1\" cannot be given to a running virtual machine.", arguments.at(i)));
            }
            commands.append(PlugCommand{QString(kind->command), whole});
            continue;
        }
        const Result<QJsonObject> object = parseOption(arguments.at(i + 1), QString(kind->head));
        if (!object) {
            return fail(object.error());
        }
        commands.append(PlugCommand{QString(kind->command), *object});
    }
    return commands;
}

} // namespace PlasmaVm::PlugCommands
