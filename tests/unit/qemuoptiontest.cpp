// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "qemu/qemuoption.h"
#include "referencesplit.h"

#include <QTest>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;

class QemuOptionTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void escaping_data()
    {
        QTest::addColumn<QString>("value");
        QTest::addColumn<QString>("escaped");
        QTest::newRow("plain") << u"/vms/a/disk.qcow2"_s << u"/vms/a/disk.qcow2"_s;
        QTest::newRow("comma") << u"/vms/a,b/disk.qcow2"_s << u"/vms/a,,b/disk.qcow2"_s;
        QTest::newRow("two commas") << u"a,,b"_s << u"a,,,,b"_s;
        QTest::newRow("trailing comma") << u"a,"_s << u"a,,"_s;
        QTest::newRow("equals and space") << u"/vms/my vm/a=b.raw"_s << u"/vms/my vm/a=b.raw"_s;
        QTest::newRow("empty") << QString() << QString();
        QTest::newRow("non-ASCII") << u"/vms/café,x"_s << u"/vms/café,,x"_s;
    }

    void escaping()
    {
        QFETCH(QString, value);
        QFETCH(QString, escaped);
        QCOMPARE(escapeQemuValue(value), escaped);
    }

    // GEN-4: QEMU's own splitting rule gives back exactly what went in.
    void roundTripThroughQemusRule_data()
    {
        QTest::addColumn<QString>("value");
        for (const QString &value : {u"plain"_s, u"a,b"_s, u",leading"_s, u"trailing,"_s, u",,"_s, u"a=b,c=d"_s, u"with space"_s, u",=,=,"_s, u"é,è"_s}) {
            QTest::newRow(qPrintable(value)) << value;
        }
    }

    void roundTripThroughQemusRule()
    {
        QFETCH(QString, value);
        const QString option = QemuOptions().add("first"_L1, u"x"_s).add("path"_L1, value).add("last"_L1, u"y"_s).text();
        const QList<std::pair<QString, QString>> parts = TestSupport::splitLikeQemu(option);
        QCOMPARE(parts.size(), 3);
        QCOMPARE(parts.at(0), (std::pair{u"first"_s, u"x"_s}));
        QCOMPARE(parts.at(1), (std::pair{u"path"_s, value}));
        QCOMPARE(parts.at(2), (std::pair{u"last"_s, u"y"_s}));
    }

    void building()
    {
        QCOMPARE(QemuOptions(u"socket"_s).add("id"_L1, u"qmp0"_s).addOnOff("server"_L1, true).addOnOff("wait"_L1, false).text(),
                 u"socket,id=qmp0,server=on,wait=off"_s);
        QCOMPARE(QemuOptions().add("chassis"_L1, 3).text(), u"chassis=3"_s);
        QCOMPARE(QemuOptions().text(), QString());
    }
};

QTEST_GUILESS_MAIN(QemuOptionTest)

#include "qemuoptiontest.moc"
