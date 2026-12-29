// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "unattended/answerfile.h"

#include <KLocalizedString>

#include <QLocale>
#include <QSet>
#include <QTimeZone>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm::WindowsRegional
{

namespace
{

bool byName(const Choice &left, const Choice &right)
{
    return left.name.localeAwareCompare(right.name) < 0;
}

} // namespace

const QList<Choice> &keyboards()
{
    // The language and the layout by their numbers in Windows, and the same layout here.
    static const QList<Choice> list = [] {
        QList<Choice> choices{
            {u"0409:00000409"_s, i18nc("keyboard layout", "US"), u"us"_s},
            {u"0409:00020409"_s, i18nc("keyboard layout", "US International"), u"us(intl)"_s},
            {u"0809:00000809"_s, i18nc("keyboard layout", "United Kingdom"), u"gb"_s},
            {u"0407:00000407"_s, i18nc("keyboard layout", "German"), u"de"_s},
            {u"0807:00000807"_s, i18nc("keyboard layout", "Swiss German"), u"ch"_s},
            {u"100c:0000100c"_s, i18nc("keyboard layout", "Swiss French"), u"ch(fr)"_s},
            {u"0413:00000413"_s, i18nc("keyboard layout", "Dutch"), u"nl"_s},
            {u"0813:00000813"_s, i18nc("keyboard layout", "Belgian (Period)"), u"be"_s},
            {u"040c:0000040c"_s, i18nc("keyboard layout", "French"), u"fr"_s},
            {u"0c0c:00001009"_s, i18nc("keyboard layout", "Canadian French"), u"ca"_s},
            {u"040a:0000040a"_s, i18nc("keyboard layout", "Spanish"), u"es"_s},
            {u"080a:0000080a"_s, i18nc("keyboard layout", "Latin American"), u"latam"_s},
            {u"0410:00000410"_s, i18nc("keyboard layout", "Italian"), u"it"_s},
            {u"0816:00000816"_s, i18nc("keyboard layout", "Portuguese"), u"pt"_s},
            {u"0416:00000416"_s, i18nc("keyboard layout", "Brazilian"), u"br"_s},
            {u"0406:00000406"_s, i18nc("keyboard layout", "Danish"), u"dk"_s},
            {u"0414:00000414"_s, i18nc("keyboard layout", "Norwegian"), u"no"_s},
            {u"041d:0000041d"_s, i18nc("keyboard layout", "Swedish"), u"se"_s},
            {u"040b:0000040b"_s, i18nc("keyboard layout", "Finnish"), u"fi"_s},
            {u"0415:00000415"_s, i18nc("keyboard layout", "Polish (Programmers)"), u"pl"_s},
            {u"0405:00000405"_s, i18nc("keyboard layout", "Czech"), u"cz"_s},
            {u"041b:0000041b"_s, i18nc("keyboard layout", "Slovak"), u"sk"_s},
            {u"040e:0000040e"_s, i18nc("keyboard layout", "Hungarian"), u"hu"_s},
            {u"041f:0000041f"_s, i18nc("keyboard layout", "Turkish Q"), u"tr"_s},
            {u"0411:00000411"_s, i18nc("keyboard layout", "Japanese"), u"jp"_s},
        };
        std::ranges::sort(choices, byName);
        return choices;
    }();
    return list;
}

const QList<Choice> &regions()
{
    static const QList<Choice> list = [] {
        QList<Choice> choices;
        for (const auto &id :
             {u"en-US"_s, u"en-GB"_s, u"en-IE"_s, u"en-CA"_s, u"en-AU"_s, u"en-NZ"_s, u"en-ZA"_s, u"en-IN"_s, u"nl-NL"_s, u"nl-BE"_s, u"fr-BE"_s, u"fr-FR"_s,
              u"fr-CH"_s, u"fr-CA"_s, u"de-DE"_s, u"de-AT"_s, u"de-CH"_s, u"es-ES"_s, u"es-MX"_s, u"es-AR"_s, u"it-IT"_s, u"it-CH"_s, u"pt-PT"_s, u"pt-BR"_s,
              u"da-DK"_s, u"nb-NO"_s, u"sv-SE"_s, u"fi-FI"_s, u"pl-PL"_s, u"cs-CZ"_s, u"sk-SK"_s, u"hu-HU"_s, u"ro-RO"_s, u"bg-BG"_s, u"hr-HR"_s, u"sl-SI"_s,
              u"et-EE"_s, u"lv-LV"_s, u"lt-LT"_s, u"el-GR"_s, u"tr-TR"_s, u"uk-UA"_s, u"he-IL"_s, u"ja-JP"_s, u"ko-KR"_s, u"zh-CN"_s, u"zh-TW"_s}) {
            const QLocale locale(id);
            choices.append(
                {id,
                 i18nc("a language and a country", "%1 (%2)", QLocale::languageToString(locale.language()), QLocale::territoryToString(locale.territory()))});
        }
        std::ranges::sort(choices, byName);
        return choices;
    }();
    return list;
}

const QList<Choice> &timeZones()
{
    static const QList<Choice> list = [] {
        QSet<QByteArray> seen;
        QList<Choice> choices;
        const QList<QByteArray> known = QTimeZone::availableTimeZoneIds();
        for (const QByteArray &iana : known) {
            const QByteArray windows = QTimeZone::ianaIdToWindowsId(iana);
            if (!windows.isEmpty() && !seen.contains(windows)) {
                seen.insert(windows);
                // A city says more than the name of Windows, so both are there.
                const QByteArray here = QTimeZone::systemTimeZoneId();
                const QByteArray city = QTimeZone::ianaIdToWindowsId(here) == windows ? here : QTimeZone::windowsIdToDefaultIanaId(windows);
                choices.append(
                    {QString::fromLatin1(windows),
                     i18nc("a time zone and a place in it", "%1 (%2)", QString::fromLatin1(windows), QString::fromLatin1(city).replace(u'_', u' '))});
            }
        }
        if (!seen.contains("UTC")) {
            choices.append({u"UTC"_s, u"UTC"_s});
        }
        std::ranges::sort(choices, byName);
        return choices;
    }();
    return list;
}

QString keyboardFor(const QString &layoutId)
{
    const QList<Choice> &known = keyboards();
    auto found = std::ranges::find(known, layoutId, &Choice::layout);
    if (found == known.cend()) {
        // A variant that Windows does not have, such as one without dead keys.
        found = std::ranges::find(known, layoutId.section(u'(', 0, 0), &Choice::layout);
    }
    return found == known.cend() ? u"0409:00000409"_s : found->id;
}

QString regionFor(const QString &localeName)
{
    QString name = localeName.section(u'.', 0, 0);
    name.replace(u'_', u'-');
    return std::ranges::contains(regions(), name, &Choice::id) ? name : u"en-US"_s;
}

QString timeZoneFor(const QByteArray &ianaId)
{
    const QByteArray windows = QTimeZone::ianaIdToWindowsId(ianaId);
    return windows.isEmpty() ? u"UTC"_s : QString::fromLatin1(windows);
}

} // namespace PlasmaVm::WindowsRegional
