// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "osinfo/oslist.h"
#include "osinfo/osgroups.h"
#include "profile/profile.h"

#include <QFile>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;

class OsListTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    // OS-4: the generic entries are always there.
    void builtInEntries()
    {
        const QList<OsEntry> builtIn = OsList::builtIn();
        QCOMPARE(builtIn.size(), 4);
        for (const OsEntry &entry : builtIn) {
            QCOMPARE(OsList::find(entry.id), std::optional(entry));
            QVERIFY(entry.memoryMiB > 0 && entry.cpus > 0 && entry.diskBytes > 0);
        }
        QVERIFY(!OsList::find(u"no-such-system"_s).has_value());
    }

    // OS-1. Every identifier must be storable in vm.json.
    void identifiers()
    {
        static const QRegularExpression expression(u"^[a-z0-9][a-z0-9._-]{0,63}\\z"_s);
        QSet<QString> seen;
        const QList<OsEntry> entries = OsList::all();
        for (const OsEntry &entry : entries) {
            QVERIFY2(expression.match(entry.id).hasMatch(), qPrintable(entry.id));
            QVERIFY2(!seen.contains(entry.id), qPrintable(entry.id));
            seen.insert(entry.id);
        }
    }

    void database()
    {
        if (!OsList::hasDatabase()) {
            QSKIP("libosinfo or its database is not available");
        }
        const std::optional<OsEntry> debian = OsList::find(u"debian12"_s);
        QVERIFY(debian.has_value());
        QVERIFY(debian->family == OsFamily::Linux);
        QVERIFY(debian->memoryMiB >= 512);
        QVERIFY(debian->diskBytes > 0);
        QVERIFY(debian->virtioVideo && debian->virtioDisk);
        const std::optional<OsEntry> windows = OsList::find(u"win11"_s);
        QVERIFY(windows.has_value());
        QVERIFY(windows->family == OsFamily::Windows);
        // The database only has a minimum for it: 4 GiB of memory and a disk of 64 GiB.
        QVERIFY(windows->memoryMiB > 4096);
        QVERIFY(windows->diskBytes > 64LL * 1024 * 1024 * 1024);
        QVERIFY(!windows->virtioVideo && !windows->virtioDisk);
    }

    // OS-5: numbers count as numbers.
    void naturalOrder()
    {
        QVERIFY(OsGroups::naturalCompare(u"9.4"_s, u"10.0"_s) < 0);
        QVERIFY(OsGroups::naturalCompare(u"9.10"_s, u"9.9"_s) > 0);
        QVERIFY(OsGroups::naturalCompare(u"debian"_s, u"Debian"_s) == 0);
        QVERIFY(OsGroups::naturalCompare(u"007"_s, u"7"_s) == 0);
        QVERIFY(OsGroups::naturalCompare(u"0"_s, u"00"_s) == 0);
        QVERIFY(OsGroups::naturalCompare(u"8"_s, u"8.1"_s) < 0);
        QVERIFY(OsGroups::naturalCompare({}, u"a"_s) < 0);
        QVERIFY(OsGroups::naturalCompare(u"99999999999999999999999"_s, u"100000000000000000000000"_s) < 0);
    }

    void grouping_data()
    {
        QTest::addColumn<int>("maker");
        QTest::addColumn<QString>("product");
        QTest::addColumn<QStringList>("versionsInOrder");
        const auto row = [](const char *name, OsMaker maker, const QString &product, const QStringList &versions) {
            QTest::newRow(name) << static_cast<int>(maker) << product << versions;
        };
        row("dos", OsMaker::Microsoft, u"MS-DOS (also for Microsoft Windows 1.0 to 3.11)"_s, {u"6.22"_s});
        row("windows", OsMaker::Microsoft, u"Microsoft Windows"_s, {u"11"_s, u"10"_s, u"8.1"_s, u"8"_s, u"7"_s, u"Vista"_s, u"XP"_s});
        row("server", OsMaker::Microsoft, u"Microsoft Windows Server"_s, {u"2025"_s, u"2022"_s, u"2019"_s, u"2016"_s, u"2012 R2"_s, u"2012"_s, u"2008 R2"_s});
        row("red hat", OsMaker::Linux, u"Red Hat Enterprise Linux"_s, {});
        row("fedora", OsMaker::Linux, u"Fedora"_s, {u"44"_s, u"43"_s, u"35"_s, u"6"_s});
        row("debian", OsMaker::Linux, u"Debian"_s, {u"13"_s, u"12"_s, u"5.0"_s});
        row("arch", OsMaker::Linux, u"Arch Linux"_s, {QString()});
        row("gentoo", OsMaker::Linux, u"Gentoo Linux"_s, {QString()});
        row("freebsd", OsMaker::Bsd, u"FreeBSD"_s, {});
        row("netbsd", OsMaker::Bsd, u"NetBSD"_s, {});
        row("fortigate", OsMaker::Appliance, u"FortiGate-VM"_s, {});
        row("vyos", OsMaker::Appliance, u"VyOS"_s, {});
        row("routeros", OsMaker::Appliance, u"MikroTik RouterOS"_s, {});
        row("macos", OsMaker::Other, u"MacOS X"_s, {u"10.7 Lion"_s, u"10.6 Snow Leopard"_s});
        row("freedos", OsMaker::Other, u"FreeDOS"_s, {});
    }

    // OS-5: the ways in which the database names its systems.
    void groupingOfNames()
    {
        const auto entry = [](const QString &id, const QString &name, const QString &distro, const QString &version) {
            OsEntry result;
            result.id = id;
            result.name = name;
            result.distro = distro;
            result.version = version;
            result.family = OsFamily::Linux;
            return result;
        };
        const QList<OsGroup> groups = OsGroups::group({
            entry(u"f6"_s, u"Fedora Core 6"_s, u"fedora"_s, u"6"_s),
            entry(u"f35"_s, u"Fedora 35"_s, u"fedora"_s, u"35"_s),
            entry(u"f44"_s, u"Fedora Linux 44"_s, u"fedora"_s, u"44"_s),
            entry(u"fu"_s, u"Fedora"_s, u"fedora"_s, u"unknown"_s),
            entry(u"fr"_s, u"Fedora Rawhide"_s, u"fedora"_s, u"Rawhide"_s),
            entry(u"fc1"_s, u"Fedora CoreOS"_s, u"fedora"_s, u"Next"_s),
            entry(u"s43"_s, u"Fedora Silverblue 43"_s, u"fedora"_s, u"43"_s),
            entry(u"s44"_s, u"Fedora Silverblue 44"_s, u"fedora"_s, u"44"_s),
            entry(u"sr"_s, u"Fedora Silverblue Rawhide"_s, u"fedora"_s, u"Rawhide"_s),
            entry(u"l42"_s, u"openSUSE Leap 42.3"_s, u"opensuse"_s, u"42.3"_s),
            entry(u"l15"_s, u"openSUSE Leap 15.6"_s, u"opensuse"_s, u"15.6"_s),
            entry(u"l16"_s, u"openSUSE Leap 16.0"_s, u"opensuse"_s, u"16.0"_s),
            entry(u"tw"_s, u"openSUSE Tumbleweed"_s, u"opensuse"_s, u"tumbleweed"_s),
            entry(u"arch"_s, u"Arch Linux"_s, u"archlinux"_s, {}),
        });
        QStringList found;
        for (const OsProduct &product : groups.at(1).products) {
            QStringList labels;
            for (const OsRelease &release : product.releases) {
                labels.append(release.label);
            }
            found.append(product.name + u": "_s + labels.join(u", "_s));
        }
        const QStringList expected{
            u"Arch Linux: "_s,
            u"Fedora: 44, 35, 6, Rawhide, CoreOS Next, Unknown"_s,
            u"Fedora Silverblue: 44, 43, Rawhide"_s,
            u"openSUSE Leap: 16.0, 15.6, 42.3"_s,
            u"openSUSE Tumbleweed: "_s,
        };
        QCOMPARE(found, expected);
    }

    // OS-5, with the installed database.
    void grouping()
    {
        if (!OsList::hasDatabase()) {
            QSKIP("libosinfo or its database is not available");
        }
        QFETCH(int, maker);
        QFETCH(QString, product);
        QFETCH(QStringList, versionsInOrder);
        const QList<OsGroup> groups = OsGroups::group(OsList::all());
        QCOMPARE(groups.size(), 5);
        const OsGroup &group = groups.at(maker);
        QVERIFY(group.maker == static_cast<OsMaker>(maker));
        const auto found = std::ranges::find(group.products, product, &OsProduct::name);
        QVERIFY(found != group.products.cend());
        const QList<OsRelease> &releases = found->releases;
        // A newer database may have newer versions.
        QStringList known;
        for (const OsRelease &release : releases) {
            if (versionsInOrder.contains(release.label)) {
                known.append(release.label);
            }
        }
        QCOMPARE(known, versionsInOrder);
        if (static_cast<OsMaker>(maker) != OsMaker::Microsoft) {
            // Numbered versions come first and go down.
            bool numbered = true;
            for (qsizetype i = 1; i < releases.size(); ++i) {
                const bool isNumber = !releases.at(i).label.isEmpty() && releases.at(i).label.front().isDigit()
                    && !releases.at(i).label.contains(u"unknown"_s, Qt::CaseInsensitive);
                QVERIFY2(numbered || !isNumber, qPrintable(releases.at(i).label));
                // openSUSE Leap went from 42 back to 15.
                QVERIFY2(!isNumber || OsGroups::naturalCompare(releases.at(i - 1).label, releases.at(i).label) >= 0, qPrintable(releases.at(i).label));
                numbered = isNumber;
            }
        }
    }

    // Nothing disappears, and every product can be told apart.
    void groupingIsComplete()
    {
        const QList<OsEntry> entries = OsList::all();
        QSet<QString> ids;
        const QList<OsGroup> groups = OsGroups::group(entries);
        for (const OsGroup &group : groups) {
            QSet<QString> names;
            for (const OsProduct &product : group.products) {
                QVERIFY2(!product.name.isEmpty() && !names.contains(product.name), qPrintable(product.name));
                names.insert(product.name);
                QVERIFY(!product.releases.isEmpty());
                QSet<QString> labels;
                for (const OsRelease &release : product.releases) {
                    QVERIFY2(product.releases.size() == 1 || !release.label.isEmpty(), qPrintable(release.entry.id));
                    QVERIFY2(!labels.contains(release.label), qPrintable(release.entry.id));
                    labels.insert(release.label);
                    ids.insert(release.entry.id);
                }
            }
            QVERIFY(group.maker == OsMaker::Appliance || group.products.constLast().name.startsWith(u"Other"_s));
        }
        QCOMPARE(ids.size(), entries.size());
        QCOMPARE(OsGroups::group({}).size(), 5);
    }

    // OS-3.
    void defaultsFitTheHost()
    {
        OsEntry entry;
        entry.memoryMiB = 8192;
        entry.cpus = 8;
        entry.diskBytes = 1024;
        QCOMPARE(Profiles::resources(entry, 32768, 16), (ResourceDefaults{8192, 8, 1024}));
        QCOMPARE(Profiles::resources(entry, 8192, 4), (ResourceDefaults{4096, 2, 1024}));
        QCOMPARE(Profiles::resources(entry, 1, 1), (ResourceDefaults{16, 1, 1024}));
        // Nothing recommended: the general defaults.
        QCOMPARE(Profiles::resources(OsEntry{}, 32768, 16), ResourceDefaults{});
    }

    void windows10Or11_data()
    {
        QTest::addColumn<QString>("database");
        QTest::addColumn<QByteArray>("label");
        QTest::addColumn<QByteArray>("publisher");
        QTest::addColumn<QByteArray>("date");
        QTest::addColumn<QString>("expected");
        const QByteArray microsoft = "MICROSOFT CORPORATION";
        QTest::newRow("windows 10") << u"win11"_s << QByteArray("CCCOMA_X64FRE_EN-US_DV9") << microsoft << QByteArray("20171214") << u"win10"_s;
        QTest::newRow("windows 11") << u"win11"_s << QByteArray("CCCOMA_X64FRE_EN-US_DV9") << microsoft << QByteArray("20251014") << u"win11"_s;
        QTest::newRow("volume licence 11") << QString() << QByteArray("CPBA_X64FRE_EN-GB_DV9") << microsoft << QByteArray("20250907") << u"win11"_s;
        QTest::newRow("volume licence 10") << QString() << QByteArray("CPBA_X64FRE_EN-US_DV5") << microsoft << QByteArray("20190907") << u"win10"_s;
        QTest::newRow("last month of 10") << u"win11"_s << QByteArray("CCSA_X64FRE_NL-NL_DV5") << microsoft << QByteArray("20210531") << u"win10"_s;
        QTest::newRow("volume licence 10, 32 bits") << QString() << QByteArray("CPBA_X86FRE_EN-US_DV5") << microsoft << QByteArray("20220907") << u"win10"_s;
        QTest::newRow("server") << u"win2k25"_s << QByteArray("SSS_X64FREV_EN-US_DV9") << microsoft << QByteArray("20261014") << u"win2k25"_s;
        QTest::newRow("other publisher") << QString() << QByteArray("CPBA_X64FRE_EN-GB_DV9") << QByteArray("SOMEBODY") << QByteArray("20250907") << QString();
        QTest::newRow("too old") << QString() << QByteArray("CPBA_X64FRE_EN-US_DV5") << microsoft << QByteArray("20120907") << QString();
        QTest::newRow("no date") << u"win11"_s << QByteArray("CCSA_X64FRE_EN-US_DV5") << microsoft << QByteArray("\0\0\0\0\0\0", 6) << u"win11"_s;
        QTest::newRow("arm") << u"win11"_s << QByteArray("CCCOMA_A64FRE_EN-US_DV9") << microsoft << QByteArray("20171214") << u"win11"_s;
    }

    // Labels and dates of real images; the database cannot tell these apart.
    void windows10Or11()
    {
        QFETCH(QString, database);
        QFETCH(QByteArray, label);
        QFETCH(QByteArray, publisher);
        QFETCH(QByteArray, date);
        QByteArray descriptor(2048, ' ');
        descriptor.replace(0, 6, "\1CD001");
        descriptor.replace(40, label.size(), label);
        descriptor.replace(318, publisher.size(), publisher);
        descriptor.replace(813, date.size(), date);
        QTEST(OsList::correctWindows(database, descriptor), "expected");
        QCOMPARE(OsList::correctWindows(database, descriptor.first(2000)), database);
        QCOMPARE(OsList::correctWindows(database, QByteArray(2048, '\0')), database);
        QCOMPARE(OsList::is32BitWindows(descriptor), label.contains("X86") && publisher != "SOMEBODY");
        QVERIFY(!OsList::is32BitWindows(descriptor.first(2000)));
    }

    void unrecognisedIso()
    {
        QTemporaryDir temp;
        const QString path = temp.filePath(u"plain.iso"_s);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.resize(1024 * 1024));
        file.close();
        QVERIFY(!OsList::detect(path).has_value());
        QVERIFY(!OsList::detect(temp.filePath(u"missing.iso"_s)).has_value());
        QVERIFY(!OsList::detect(temp.path()).has_value());
    }
};

QTEST_GUILESS_MAIN(OsListTest)

#include "oslisttest.moc"
