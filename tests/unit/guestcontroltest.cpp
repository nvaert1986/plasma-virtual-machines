// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/guestcontrol.h"

#include <QTest>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;

class GuestControlTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void parsesKeys_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QStringList>("keys");
        QTest::newRow("single") << u"a"_s << QStringList{u"a"_s};
        QTest::newRow("combination") << u"ctrl-alt-delete"_s << QStringList{u"ctrl"_s, u"alt"_s, u"delete"_s};
        QTest::newRow("plus and case") << u"Ctrl+Alt+Del"_s << QStringList{u"ctrl"_s, u"alt"_s, u"delete"_s};
        QTest::newRow("aliases") << u"super-enter"_s << QStringList{u"meta_l"_s, u"ret"_s};
        QTest::newRow("empty") << QString() << QStringList{};
        QTest::newRow("empty part") << u"ctrl--a"_s << QStringList{};
        QTest::newRow("odd characters") << u"ctrl-a\"}"_s << QStringList{};
        QTest::newRow("too many") << u"a-b-c-d-e-f-g-h-i"_s << QStringList{};
    }

    void parsesKeys()
    {
        QFETCH(QString, text);
        QFETCH(QStringList, keys);
        const Result<QStringList> parsed = GuestControl::parseKeys(text);
        QCOMPARE(parsed.has_value(), !keys.isEmpty());
        QCOMPARE(parsed.value_or(QStringList{}), keys);
    }
};

QTEST_GUILESS_MAIN(GuestControlTest)

#include "guestcontroltest.moc"
