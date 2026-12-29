// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Routers and firewalls with their profiles (APL-1). The files are in images/appliances, under the names of their makers.
// What is not there is skipped.

#include "itestsupport.h"

#include "config/vmstore.h"

#include <QDir>
#include <QRegularExpression>
#include <QTest>

using namespace PlasmaVm;
using namespace PlasmaVm::ITest;
using namespace Qt::StringLiterals;

class ApplianceITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();

private Q_SLOTS:
    void initTestCase()
    {
        if (const QString reason = env.unavailableReason(); !reason.isEmpty()) {
            QSKIP(qPrintable(reason));
        }
    }
    void cleanupTestCase()
    {
        env.destroyAll();
    }
    void cleanup()
    {
        env.stopAll();
    }

    void starts_data()
    {
        QTest::addColumn<QString>("files");
        QTest::addColumn<QString>("system");
        QTest::addColumn<QStringList>("options");
        QTest::addColumn<int>("cards");
        QTest::addColumn<QString>("console");
        QTest::newRow("routeros") << u"chr-*.img"_s << u"routeros"_s << QStringList{u"--import-format"_s, u"raw"_s} << 2 << u"CHR Login:"_s;
        QTest::newRow("opnsense") << u"OPNsense-*-nano-amd64.img"_s << u"opnsense"_s << QStringList{u"--import-format"_s, u"raw"_s} << 2
                                  << u"vtnet1[\\s\\S]*login:"_s;
        QTest::newRow("vyos") << u"vyos*.iso"_s << u"vyos"_s << QStringList{u"--disk"_s, u"10G"_s} << 2 << u"vyos login:"_s;
        QTest::newRow("fortigate") << u"fortios*.qcow2"_s << u"fortigate"_s << QStringList() << 3 << u"FortiGate-VM64-KVM login:"_s;
    }

    void starts()
    {
        QFETCH(QString, files);
        QFETCH(QString, system);
        QFETCH(QStringList, options);
        QFETCH(int, cards);
        QFETCH(QString, console);
        const QDir folder(env.imagesDir() + u"/appliances"_s);
        const QStringList found = folder.entryList({files}, QDir::Files);
        if (found.isEmpty()) {
            QSKIP(qPrintable(u"%1 is missing"_s.arg(files)));
        }
        const QString name = u"appliance-"_s + system;
        const QString file = folder.filePath(found.constLast());
        const QStringList source{file.endsWith(u".iso"_s) ? u"--iso"_s : u"--import"_s, file};
        const Outcome created = env.tool(QStringList{u"create"_s, name, u"--os"_s, system, u"--accel"_s, env.accel()} + source + options);
        QVERIFY2(created.exitCode == 0, qPrintable(created.err));
        env.adopt(name);
        QCOMPARE(VmStore::load(env.folderOf(name))->nics.size(), cards);
        const Outcome started = env.tool({u"start"_s, name}, 60000);
        QVERIFY2(started.exitCode == 0, qPrintable(started.err));
        const bool answers = env.waitForLog(name, QRegularExpression(console), env.bootTimeoutMs());
        env.keepScreenshot(name);
        QVERIFY(answers);
    }
};

QTEST_GUILESS_MAIN(ApplianceITest)

#include "applianceitest.moc"
