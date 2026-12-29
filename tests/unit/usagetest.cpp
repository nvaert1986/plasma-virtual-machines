// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// What a running VM uses (USE-5): the parts that take text from the kernel, QEMU and a switch.

#include "lifecycle/usage.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QTest>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;

class UsageTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void kernelText()
    {
        QCOMPARE(Usage::processorTime("usage_usec 1234567\nuser_usec 1000000\nsystem_usec 234567\n"), std::optional<qint64>(1234567));
        QCOMPARE(Usage::processorTime("user_usec 5\nusage_usec 7"), std::optional<qint64>(7));
        for (const char *text : {"", "usage_usec", "usage_usec x\n", "usage_usec -5\n", "usage_usecs 5\n", "usage_usec 99999999999999999999\n"}) {
            QVERIFY2(!Usage::processorTime(text), text);
        }
        // The cache of the disk images does not count, and neither do names that only begin the same.
        QCOMPARE(Usage::memoryOf("anon 1000\nfile 500000\nshmem 24\nanon_thp 7\n"), 1024);
        QCOMPARE(Usage::memoryOf("file 5\n"), 0);

        QCOMPARE(Usage::interfaceOf("pos:\t0\nflags:\t02104002\nmnt_id:\t15\niff:\ttap3\n"), u"tap3"_s);
        for (const char *text : {"", "pos:\t0\n", "iff:\n", "iff:\t../../etc\n", "iff:\t..\n"}) {
            QVERIFY2(Usage::interfaceOf(text).isEmpty(), text);
        }
    }

    void cards()
    {
        const QByteArray text = "00000000000a 10 20\n00000000000b 30 40\n00000000000c 1\n00000000000d x 5\n00000000000e -1 5\n";
        // The switch says first what came from the guest.
        QCOMPARE(Usage::cardTraffic(text, u"00000000000b"_s), std::optional(Usage::Traffic{40, 30}));
        for (const QString &card : {u"00000000000c"_s, u"00000000000d"_s, u"00000000000e"_s, u"00000000000f"_s, QString()}) {
            QVERIFY(!Usage::cardTraffic(text, card));
        }
    }

    void disks()
    {
        const auto traffic = [](const QByteArray &json) {
            return Usage::diskTraffic(QJsonDocument::fromJson(json).array());
        };
        QCOMPARE(traffic(R"([{"stats":{"rd_bytes":5,"wr_bytes":6}},{"stats":{"rd_bytes":10,"wr_bytes":20}}])"), (Usage::Traffic{15, 26}));
        QCOMPARE(traffic(R"([{"stats":{"rd_bytes":-5,"wr_bytes":"6"}},7,{"stats":[]},{}])"), (Usage::Traffic{0, 0}));
        QCOMPARE(Usage::diskTraffic(QJsonValue()), (Usage::Traffic{0, 0}));
    }

    void points()
    {
        const Usage::Counters before{1000, 5'000'000, 100, {{u"net0"_s, {100, 200}}}, false, Usage::Traffic{0, 0}};
        // Two seconds later, in which two of four processors were busy.
        Usage::Counters after{3000, 9'000'000, 300, {{u"net0"_s, {4100, 200}}}, false, Usage::Traffic{0, 1000}};
        const std::optional<Usage::Point> point = Usage::between(before, after, 4);
        QVERIFY(point.has_value());
        QCOMPARE(point->atMs, 3000);
        QCOMPARE(point->processor, 0.5);
        QCOMPARE(point->memoryBytes, 300);
        QVERIFY(point->network.has_value() && point->disk.has_value());
        QCOMPARE(point->network->in, 2000.0);
        QCOMPARE(point->network->out, 0.0);
        QCOMPARE(point->disk->out, 500.0);

        // QEMU has other work too, but the graph ends at 100 %.
        QCOMPARE(Usage::between(before, after, 1)->processor, 1.0);
        // A card or disk that was taken out, or that nobody could count.
        after.network = {{u"net0"_s, {50, 200}}};
        after.disk.reset();
        const std::optional<Usage::Point> less = Usage::between(before, after, 4);
        QVERIFY(less.has_value() && !less->network && !less->disk);
        // A card that did not answer the last time, or is new, does not bring all its traffic at once.
        after.network = {{u"net0"_s, {4100, 200}}, {u"net1"_s, {1'000'000'000, 5}}};
        QCOMPARE(Usage::between(before, after, 4)->network->in, 2000.0);
        // Started again, or asked twice at the same moment.
        after.cpuMicroseconds = 1;
        QVERIFY(!Usage::between(before, after, 4));
        QVERIFY(!Usage::between(before, before, 4));
        after.cpuMicroseconds = 9'000'000;
        QVERIFY(!Usage::between(before, after, 0));
    }

    void noSuchVm()
    {
        QVERIFY(!Usage::read(QUuid::createUuid()));
    }
};

QTEST_GUILESS_MAIN(UsageTest)

#include "usagetest.moc"
