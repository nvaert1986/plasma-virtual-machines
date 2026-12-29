// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "keyboard/keyboardlayouts.h"

#include "util/fileio.h"

#include <KConfig>
#include <KConfigGroup>

#include <QRegularExpression>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm::KeyboardLayouts
{

bool isId(const QString &id)
{
    static const QRegularExpression expression(u"^[a-z][a-z0-9_]{1,31}(\\([A-Za-z0-9_-]{1,48}\\))?\\z"_s);
    return expression.match(id).hasMatch();
}

QList<KeyboardLayout> parse(const QByteArray &rules)
{
    enum class Section {
        Other,
        Layout,
        Variant
    };
    Section section = Section::Other;
    QList<KeyboardLayout> layouts;
    const QStringList lines = QString::fromUtf8(rules).split(u'\n');
    for (const QString &line : lines) {
        if (line.startsWith(u'!')) {
            const QStringView title = QStringView(line).mid(1).trimmed();
            section = title == "layout"_L1 ? Section::Layout : title == "variant"_L1 ? Section::Variant : Section::Other;
            continue;
        }
        const QString text = line.trimmed();
        const qsizetype space = text.indexOf(u' ');
        if (section == Section::Other || space <= 0) {
            continue;
        }
        QString id = text.first(space);
        QString name = text.sliced(space).trimmed();
        if (section == Section::Variant) {
            // `intl  us: English (US, intl., with dead keys)`
            const qsizetype colon = name.indexOf(u": "_s);
            if (colon <= 0) {
                continue;
            }
            id = name.first(colon) + u'(' + id + u')';
            name = name.sliced(colon + 2).trimmed();
        }
        // `custom` is a place for a layout that somebody made themselves; it is empty as a rule.
        if (isId(id) && id != "custom"_L1 && !name.isEmpty()) {
            layouts.append({id, name});
        }
    }
    std::ranges::sort(layouts, [](const KeyboardLayout &left, const KeyboardLayout &right) {
        const int order = left.name.localeAwareCompare(right.name);
        return order != 0 ? order < 0 : left.id < right.id;
    });
    return layouts;
}

QList<KeyboardLayout> all()
{
    constexpr qint64 MaxBytes = 4LL * 1024 * 1024;
    const Result<QByteArray> rules = readFileLimited(u"/usr/share/X11/xkb/rules/evdev.lst"_s, MaxBytes);
    return rules ? parse(*rules) : QList<KeyboardLayout>();
}

QString ofThisComputer()
{
    const KConfig config(u"kxkbrc"_s, KConfig::NoGlobals);
    const KConfigGroup group = config.group(u"Layout"_s);
    const QString layout = group.readEntry("LayoutList", QStringList()).value(0);
    const QString variant = group.readEntry("VariantList", QStringList()).value(0);
    const QString id = variant.isEmpty() ? layout : layout + u'(' + variant + u')';
    return isId(id) ? id : u"us"_s;
}

} // namespace PlasmaVm::KeyboardLayouts
