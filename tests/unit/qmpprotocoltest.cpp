// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "qmp/qmpprotocol.h"

#include <QJsonDocument>
#include <QTest>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;

class QmpProtocolTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void framerSplitsLines()
    {
        QmpFramer framer;
        QVERIFY(framer.feed("{\"a\":1}\r\n{\"b\":2}\n{\"c\""));
        QCOMPARE(framer.next().value_or("<nothing>"), QByteArray("{\"a\":1}"));
        QCOMPARE(framer.next().value_or("<nothing>"), QByteArray("{\"b\":2}"));
        QVERIFY(!framer.next().has_value());
        QVERIFY(framer.feed(":3}\r\n"));
        QCOMPARE(framer.next().value_or("<nothing>"), QByteArray("{\"c\":3}"));
        QVERIFY(!framer.next().has_value());
        QVERIFY(!framer.failed());
    }

    void framerHandlesByteAtATime()
    {
        const QByteArray stream = "{\"x\":true}\r\n\r\n   \n{\"y\":false}\r\n";
        QmpFramer framer;
        QList<QByteArray> lines;
        for (const char byte : stream) {
            QVERIFY(framer.feed(QByteArrayView(&byte, 1)));
            while (const std::optional<QByteArray> line = framer.next()) {
                lines.append(*line);
            }
        }
        // Empty lines between messages are skipped.
        QCOMPARE(lines, (QList<QByteArray>{"{\"x\":true}", "{\"y\":false}"}));
    }

    // QMP-3: one unfinished message beyond the limit breaks the stream, for good.
    void framerLimit()
    {
        QmpFramer framer;
        const QByteArray chunk(1024 * 1024, 'x');
        bool ok = true;
        int chunks = 0;
        while (ok && chunks < 64) {
            ok = framer.feed(chunk);
            ++chunks;
        }
        QVERIFY(!ok);
        QCOMPARE(chunks, 17);
        QVERIFY(framer.failed());
        QVERIFY(!framer.feed("{}\n"));
        QVERIFY(!framer.next().has_value());
    }

    void framerAcceptsLargeButFiniteMessage()
    {
        QmpFramer framer;
        const QByteArray big = QByteArray(4 * 1024 * 1024, 'y') + '\n';
        QVERIFY(framer.feed(big));
        const std::optional<QByteArray> line = framer.next();
        QVERIFY(line.has_value());
        QCOMPARE(line->size(), 4 * 1024 * 1024);
    }

    void parsesGreeting()
    {
        const QmpMessage message =
            QmpMessage::parse(R"({"QMP": {"version": {"qemu": {"micro": 3, "minor": 2, "major": 10}, "package": ""}, "capabilities": ["oob"]}})");
        QCOMPARE(message.kind, QmpMessage::Kind::Greeting);
        QCOMPARE(message.qemuVersion, QVersionNumber(10, 2, 3));
    }

    void parsesReturn()
    {
        const QmpMessage message = QmpMessage::parse(R"({"return": {"status": "running", "running": true}, "id": 7})");
        QCOMPARE(message.kind, QmpMessage::Kind::Return);
        QVERIFY(message.id == 7);
        QCOMPARE(message.returnValue.toObject().value("status"_L1).toString(), u"running"_s);
    }

    void parsesError()
    {
        const QmpMessage message = QmpMessage::parse(R"({"id": 3, "error": {"class": "GenericError", "desc": "No such device"}})");
        QCOMPARE(message.kind, QmpMessage::Kind::Error);
        QVERIFY(message.id == 3);
        QCOMPARE(message.errorClass, u"GenericError"_s);
        QCOMPARE(message.errorDescription, u"No such device"_s);
    }

    void parsesEvent()
    {
        const QmpMessage message =
            QmpMessage::parse(R"({"timestamp": {"seconds": 1, "microseconds": 2}, "event": "SHUTDOWN", "data": {"guest": true, "reason": "guest-shutdown"}})");
        QCOMPARE(message.kind, QmpMessage::Kind::Event);
        QCOMPARE(message.eventName, u"SHUTDOWN"_s);
        QCOMPARE(message.eventData.value("reason"_L1).toString(), u"guest-shutdown"_s);
    }

    void invalidMessages_data()
    {
        QTest::addColumn<QByteArray>("line");
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("text") << QByteArray("hello");
        QTest::newRow("array") << QByteArray("[1,2]");
        QTest::newRow("unknown object") << QByteArray(R"({"something": 1})");
        QTest::newRow("greeting without version") << QByteArray(R"({"QMP": {}})");
        QTest::newRow("greeting with text version") << QByteArray(R"({"QMP": {"version": {"qemu": {"major": "10", "minor": 2, "micro": 3}}}})");
        QTest::newRow("greeting with negative version") << QByteArray(R"({"QMP": {"version": {"qemu": {"major": -1, "minor": 2, "micro": 3}}}})");
        QTest::newRow("error not an object") << QByteArray(R"({"error": "bad"})");
        QTest::newRow("error without class") << QByteArray(R"({"error": {"desc": "x"}})");
        QTest::newRow("event not a string") << QByteArray(R"({"event": 5})");
        QTest::newRow("event empty") << QByteArray(R"({"event": ""})");
        QTest::newRow("truncated") << QByteArray(R"({"return": {)");
        QTest::newRow("binary") << QByteArray("\x80\x81\x00\xff", 4);
    }

    void invalidMessages()
    {
        QFETCH(QByteArray, line);
        QCOMPARE(QmpMessage::parse(line).kind, QmpMessage::Kind::Invalid);
    }

    void oddIdentifiersAreIgnored()
    {
        QVERIFY(!QmpMessage::parse(R"({"return": {}, "id": "abc"})").id.has_value());
        QVERIFY(!QmpMessage::parse(R"({"return": {}, "id": -4})").id.has_value());
        QVERIFY(!QmpMessage::parse(R"({"return": {}, "id": 1.5})").id.has_value());
        QVERIFY(!QmpMessage::parse(R"({"return": {}})").id.has_value());
    }

    void encodesCommands()
    {
        QCOMPARE(encodeQmpCommand(u"query-status"_s, {}, 4), QByteArray("{\"execute\":\"query-status\",\"id\":4}\r\n"));
        const QByteArray withArguments = encodeQmpCommand(u"getfd"_s, QJsonObject{{u"fdname"_s, u"display"_s}}, 9);
        QVERIFY(withArguments.endsWith("\r\n"));
        const QJsonObject decoded = QJsonDocument::fromJson(withArguments).object();
        QCOMPARE(decoded.value("execute"_L1).toString(), u"getfd"_s);
        QCOMPARE(decoded.value("id"_L1).toInt(), 9);
        QCOMPARE(decoded.value("arguments"_L1).toObject().value("fdname"_L1).toString(), u"display"_s);
        // A command is exactly one line.
        QCOMPARE(withArguments.count('\n'), 1);
    }
};

QTEST_GUILESS_MAIN(QmpProtocolTest)

#include "qmpprotocoltest.moc"
