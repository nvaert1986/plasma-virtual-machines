// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "osinfo/osgroups.h"

#include "profile/appliances.h"

#include <KLocalizedString>

#include <QHash>
#include <QMap>

#include <algorithm>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm::OsGroups
{

namespace
{

bool hasDigit(const QString &text)
{
    return std::ranges::any_of(text, [](QChar character) {
        return character.isDigit();
    });
}

bool isUnknownVersion(const QString &label)
{
    return label.contains(u"unknown"_s, Qt::CaseInsensitive);
}

bool isGeneral(const OsEntry &entry)
{
    return entry.distro.isEmpty() && std::ranges::contains(QStringList{u"linux"_s, u"bsd"_s, u"windows"_s, u"other"_s}, entry.id);
}

OsMaker makerOf(const OsEntry &entry)
{
    if (Appliances::find(entry.id) != nullptr) {
        return OsMaker::Appliance;
    }
    if (entry.family == OsFamily::Windows || entry.name.startsWith("Microsoft "_L1)) {
        return OsMaker::Microsoft;
    }
    switch (entry.family) {
    case OsFamily::Linux:
        return OsMaker::Linux;
    case OsFamily::Bsd:
        return OsMaker::Bsd;
    default:
        return OsMaker::Other;
    }
}

/// The words of a name up to its version: `Red Hat Enterprise Linux 9.4` gives four words.
QStringList wordsBeforeVersion(const QString &name)
{
    const QStringList words = name.split(u' ', Qt::SkipEmptyParts);
    QStringList result;
    for (const QString &word : words) {
        if (!result.isEmpty() && (hasDigit(word) || word.startsWith(u'(') || isUnknownVersion(word))) {
            break;
        }
        result.append(word);
    }
    return result;
}

/// Systems that changed their name are one product.
QString currentName(const QString &name)
{
    static const QList<std::pair<QString, QString>> renamed{
        {u"Debian GNU/Linux "_s, u"Debian "_s},
        {u"Fedora Core "_s, u"Fedora "_s},
        {u"Fedora Linux "_s, u"Fedora "_s},
        {u"Oracle Solaris "_s, u"Solaris "_s},
    };
    for (const auto &[before, now] : renamed) {
        if (name.startsWith(before)) {
            return now + name.mid(before.size());
        }
    }
    return name;
}

/// What the names of all versions of a distribution have in common. When that is nothing,
/// the name most of them have.
QString commonName(const QList<OsEntry> &entries)
{
    QStringList common = wordsBeforeVersion(currentName(entries.constFirst().name));
    QMap<QString, int> frequency;
    for (const OsEntry &entry : entries) {
        const QStringList words = wordsBeforeVersion(currentName(entry.name));
        ++frequency[words.join(u' ')];
        const auto different = std::ranges::mismatch(common, words);
        common.erase(different.in1, common.end());
    }
    if (!common.isEmpty()) {
        return common.join(u' ');
    }
    QString most;
    for (auto it = frequency.cbegin(); it != frequency.cend(); ++it) {
        if (*it > frequency.value(most)) {
            most = it.key();
        }
    }
    return most;
}

QString versionLabel(const OsEntry &entry, const QString &product)
{
    QString label = currentName(entry.name);
    if (label.startsWith(product, Qt::CaseInsensitive)) {
        label = label.mid(product.size()).trimmed();
    }
    // Several entries can have the same name and differ only in the version.
    if (entry.version.isEmpty() || hasDigit(label) || entry.name.contains(entry.version, Qt::CaseInsensitive)) {
        return label;
    }
    if (entry.version.front().isDigit()) {
        return label.isEmpty() ? entry.version : QString(entry.version + u' ' + label);
    }
    QString version = entry.version;
    version.front() = version.front().toUpper();
    return label.isEmpty() ? version : QString(label + u' ' + version);
}

/// Numbers first, then words, then versions the database calls unknown.
int rank(const OsRelease &release)
{
    if (isUnknownVersion(release.label)) {
        return 2;
    }
    return !release.label.isEmpty() && release.label.front().isDigit() ? 0 : 1;
}

QList<OsProduct> microsoftProducts(const QList<OsEntry> &entries)
{
    OsProduct dos{i18nc("an operating system", "MS-DOS (also for Microsoft Windows 1.0 to 3.11)"), {}};
    OsProduct windows{u"Microsoft Windows"_s, {}};
    OsProduct server{u"Microsoft Windows Server"_s, {}};
    for (const OsEntry &entry : entries) {
        QString label = entry.name;
        for (const QLatin1StringView prefix : {"Microsoft "_L1, "MS-DOS "_L1, "Windows "_L1, "Server "_L1}) {
            if (label.startsWith(prefix)) {
                label = label.mid(prefix.size());
            }
        }
        const bool isDos = entry.name.contains("MS-DOS"_L1);
        const bool isServer = entry.name.contains(" Server"_L1);
        (isDos ? dos : isServer ? server : windows).releases.append({entry, label});
    }
    QList<OsProduct> all{dos, windows, server};
    QList<OsProduct> products;
    for (OsProduct &product : all) {
        // The names of Windows versions say nothing about their order.
        std::ranges::stable_sort(product.releases, [](const OsRelease &a, const OsRelease &b) {
            return a.entry.released > b.entry.released;
        });
        if (!product.releases.isEmpty()) {
            products.append(product);
        }
    }
    return products;
}

/// The products of one distribution by name. An edition with numbered versions of its own,
/// such as CentOS Stream, is a product; the rest belongs to the product it is named after.
QMap<QString, QList<OsEntry>> editions(const QList<OsEntry> &entries)
{
    QMap<QString, QList<OsEntry>> numbered;
    for (const OsEntry &entry : entries) {
        const QString name = currentName(entry.name);
        if (hasDigit(name)) {
            numbered[wordsBeforeVersion(name).join(u' ')].append(entry);
        }
    }
    numbered.removeIf([](const auto &edition) {
        return edition.value().size() < 2;
    });
    QMap<QString, QList<OsEntry>> result;
    QList<OsEntry> rest;
    for (const OsEntry &entry : entries) {
        const QString name = currentName(entry.name) + u' ';
        QString best;
        for (auto it = numbered.cbegin(); it != numbered.cend(); ++it) {
            if (it.key().size() > best.size() && name.startsWith(it.key() + u' ')) {
                best = it.key();
            }
        }
        if (best.isEmpty()) {
            rest.append(entry);
        } else {
            result[best].append(entry);
        }
    }
    if (!rest.isEmpty()) {
        result[commonName(rest)] += rest;
    }
    return result;
}

/// For sorting: openSUSE Leap went from 42 back to 15.
QString sortKey(const OsRelease &release)
{
    return release.entry.name.startsWith("openSUSE Leap 42"_L1) ? u"0 "_s + release.label : release.label;
}

QList<OsProduct> otherProducts(const QList<OsEntry> &entries)
{
    QMap<QString, QList<OsEntry>> distributions;
    for (const OsEntry &entry : entries) {
        distributions[entry.distro.isEmpty() ? wordsBeforeVersion(entry.name).join(u' ') : entry.distro].append(entry);
    }
    QMap<QString, OsProduct> byName;
    for (const QList<OsEntry> &distribution : std::as_const(distributions)) {
        const QMap<QString, QList<OsEntry>> products = editions(distribution);
        for (auto it = products.cbegin(); it != products.cend(); ++it) {
            OsProduct &product = byName[it.key()];
            product.name = it.key();
            for (const OsEntry &entry : it.value()) {
                product.releases.append({entry, versionLabel(entry, it.key())});
            }
        }
    }
    QList<OsProduct> products = byName.values();
    for (OsProduct &product : products) {
        std::ranges::stable_sort(product.releases, [](const OsRelease &a, const OsRelease &b) {
            const int rankA = rank(a);
            const int rankB = rank(b);
            return rankA != rankB ? rankA < rankB : naturalCompare(sortKey(a), sortKey(b)) > 0;
        });
        if (product.releases.size() > 1) {
            for (OsRelease &release : product.releases) {
                if (release.label.isEmpty()) {
                    release.label = i18nc("version of an operating system that has no number", "Current");
                }
            }
        }
    }
    std::ranges::stable_sort(products, [](const OsProduct &a, const OsProduct &b) {
        return naturalCompare(a.name, b.name) < 0;
    });
    return products;
}

} // namespace

int naturalCompare(const QString &a, const QString &b)
{
    qsizetype i = 0;
    qsizetype j = 0;
    const auto numberAt = [](const QString &text, qsizetype &position) {
        while (position < text.size() - 1 && text.at(position) == u'0' && text.at(position + 1).isDigit()) {
            ++position;
        }
        const qsizetype start = position;
        while (position < text.size() && text.at(position).isDigit()) {
            ++position;
        }
        return QStringView(text).sliced(start, position - start);
    };
    while (i < a.size() && j < b.size()) {
        if (a.at(i).isDigit() && b.at(j).isDigit()) {
            const QStringView numberA = numberAt(a, i);
            const QStringView numberB = numberAt(b, j);
            if (numberA.size() != numberB.size()) {
                return numberA.size() < numberB.size() ? -1 : 1;
            }
            if (const int order = numberA.compare(numberB); order != 0) {
                return order;
            }
            continue;
        }
        const QChar characterA = a.at(i++).toCaseFolded();
        const QChar characterB = b.at(j++).toCaseFolded();
        if (characterA != characterB) {
            return characterA < characterB ? -1 : 1;
        }
    }
    const qsizetype restA = a.size() - i;
    const qsizetype restB = b.size() - j;
    return restA == restB ? 0 : restA < restB ? -1 : 1;
}

QList<OsGroup> group(const QList<OsEntry> &entries)
{
    QHash<OsMaker, QList<OsEntry>> byMaker;
    QHash<OsMaker, OsEntry> general;
    for (const OsEntry &entry : entries) {
        const OsMaker maker = makerOf(entry);
        if (isGeneral(entry)) {
            general.insert(maker, entry);
        } else if (entry.name.compare("Unknown"_L1, Qt::CaseInsensitive) != 0) {
            // The database has an entry of that name without any information.
            byMaker[maker].append(entry);
        }
    }
    QList<OsGroup> groups{
        {OsMaker::Microsoft, i18nc("maker of operating systems", "Microsoft"), microsoftProducts(byMaker.value(OsMaker::Microsoft))},
        {OsMaker::Linux, i18nc("kind of operating system", "Linux"), otherProducts(byMaker.value(OsMaker::Linux))},
        {OsMaker::Bsd, i18nc("kind of operating system", "BSD"), otherProducts(byMaker.value(OsMaker::Bsd))},
        {OsMaker::Appliance, i18nc("kind of operating system", "Routers and Firewalls"), otherProducts(byMaker.value(OsMaker::Appliance))},
        {OsMaker::Other, i18nc("kind of operating system", "Other"), otherProducts(byMaker.value(OsMaker::Other))},
    };
    for (OsGroup &group : groups) {
        if (const auto found = general.constFind(group.maker); found != general.cend()) {
            group.products.append({found->name, {{*found, QString()}}});
        }
    }
    return groups;
}

bool runsOnDos(const OsEntry &entry)
{
    return entry.id.startsWith("win1."_L1) || entry.id.startsWith("win2."_L1) || entry.id.startsWith("win3."_L1);
}

} // namespace PlasmaVm::OsGroups
