// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "switch/frameswitch.h"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QLocalSocket>
#include <QProcess>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QTest>
#include <QtEndian>

using namespace PlasmaVm;
using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace
{

const QByteArray Broadcast = QByteArray::fromHex("ffffffffffff");
const QByteArray StationA = QByteArray::fromHex("525400000001");
const QByteArray StationB = QByteArray::fromHex("525400000002");
const QByteArray StationC = QByteArray::fromHex("525400000003");
const QByteArray Ipv4 = QByteArray::fromHex("0800");

FrameSwitch::Bytes bytes(const QByteArray &data)
{
    return {reinterpret_cast<const std::uint8_t *>(data.constData()), static_cast<std::size_t>(data.size())};
}

QByteArray frame(const QByteArray &to, const QByteArray &from, const QByteArray &type = Ipv4, qsizetype payload = 46)
{
    return to + from + type + QByteArray(payload, 'x');
}

QByteArray packed(const QByteArray &frame)
{
    QByteArray length(4, '\0');
    qToBigEndian(static_cast<quint32>(frame.size()), length.data());
    return length + frame;
}

PortSettings access(unsigned vlan)
{
    PortSettings settings;
    settings.kind = PortSettings::Kind::Access;
    settings.vlan = vlan;
    return settings;
}

PortSettings settings(const char *text)
{
    PortSettings silent;
    silent.kind = PortSettings::Kind::Silent;
    return PortSettings::parse(text).value_or(silent);
}

/// Everything a port has waiting.
QByteArray take(FrameSwitch &fabric, int port)
{
    QByteArray result;
    while (true) {
        const FrameSwitch::Bytes data = fabric.pending(port);
        if (data.empty()) {
            return result;
        }
        result.append(reinterpret_cast<const char *>(data.data()), static_cast<qsizetype>(data.size()));
        fabric.consume(port, data.size());
    }
}

} // namespace

class SwitchTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    // NET-15, NET-17: unknown addresses go everywhere, known ones to their port only.
    void learns()
    {
        FrameSwitch fabric;
        const int a = *fabric.addPort(FrameSwitch::PortKind::Stream);
        const int b = *fabric.addPort(FrameSwitch::PortKind::Stream);
        const int c = *fabric.addPort(FrameSwitch::PortKind::Stream);
        const QByteArray question = packed(frame(StationB, StationA));
        QVERIFY(fabric.receive(a, bytes(question), 0s));
        QCOMPARE(take(fabric, a), QByteArray());
        QCOMPARE(take(fabric, b), question);
        QCOMPARE(take(fabric, c), question);
        const QByteArray answer = packed(frame(StationA, StationB));
        QVERIFY(fabric.receive(b, bytes(answer), 0s));
        QCOMPARE(take(fabric, a), answer);
        QCOMPARE(take(fabric, c), QByteArray());
        // For an address behind the same port.
        QVERIFY(fabric.receive(b, bytes(packed(frame(StationB, StationC))), 0s));
        QVERIFY(take(fabric, a).isEmpty() && take(fabric, b).isEmpty() && take(fabric, c).isEmpty());
        // The station moves to another port.
        QVERIFY(fabric.receive(c, bytes(packed(frame(Broadcast, StationB))), 0s));
        (void)take(fabric, a);
        (void)take(fabric, b);
        QVERIFY(fabric.receive(a, bytes(question), 0s));
        QCOMPARE(take(fabric, b), QByteArray());
        QCOMPARE(take(fabric, c), question);
    }

    void forgets()
    {
        FrameSwitch fabric;
        const int a = *fabric.addPort(FrameSwitch::PortKind::Stream);
        const int b = *fabric.addPort(FrameSwitch::PortKind::Stream);
        const int c = *fabric.addPort(FrameSwitch::PortKind::Stream);
        const QByteArray toA = packed(frame(StationA, StationB));
        QVERIFY(fabric.receive(a, bytes(packed(frame(Broadcast, StationA))), 0s));
        QCOMPARE(fabric.addressCount(), 1U);
        (void)take(fabric, b);
        (void)take(fabric, c);
        QVERIFY(fabric.receive(b, bytes(toA), 100s));
        QCOMPARE(take(fabric, c), QByteArray());
        // Nothing was heard of it for too long.
        QVERIFY(fabric.receive(b, bytes(toA), 101s + FrameSwitch::AddressLifetime));
        QCOMPARE(take(fabric, c), toA);
        // The port is gone, and the others know nothing of it any more.
        fabric.removePort(b);
        QCOMPARE(fabric.addressCount(), 0U);
        QCOMPARE(fabric.portCount(), 2U);
        QVERIFY(!fabric.receive(b, bytes(toA), 500s));
    }

    // NET-17: also what a real switch keeps for itself.
    void passesEverything_data()
    {
        QTest::addColumn<QByteArray>("sent");
        QTest::newRow("spanning tree") << frame(QByteArray::fromHex("0180c2000000"), StationA, QByteArray::fromHex("0026"));
        QTest::newRow("lacp") << frame(QByteArray::fromHex("0180c2000002"), StationA, QByteArray::fromHex("8809"));
        QTest::newRow("lldp") << frame(QByteArray::fromHex("0180c200000e"), StationA, QByteArray::fromHex("88cc"));
        QTest::newRow("cdp") << frame(QByteArray::fromHex("01000ccccccc"), StationA, QByteArray::fromHex("0120"));
        QTest::newRow("vlan") << frame(StationB, StationA, QByteArray::fromHex("8100000a0800"));
        QTest::newRow("double vlan") << frame(StationB, StationA, QByteArray::fromHex("88a80064810000c80800"));
        QTest::newRow("unknown type") << frame(StationB, StationA, QByteArray::fromHex("fffe"));
        QTest::newRow("source is a group") << frame(StationB, QByteArray::fromHex("0b0000000000"));
        QTest::newRow("shortest") << frame(StationB, StationA, Ipv4, 0);
        QTest::newRow("jumbo") << frame(StationB, StationA, QByteArray::fromHex("88a80064810000c80800"), 9216);
    }

    void passesEverything()
    {
        QFETCH(QByteArray, sent);
        FrameSwitch fabric;
        const int a = *fabric.addPort(FrameSwitch::PortKind::Stream);
        const int b = *fabric.addPort(FrameSwitch::PortKind::Stream);
        const int host = *fabric.addPort(FrameSwitch::PortKind::Frames);
        // Whatever the pieces are in which it arrives.
        const QByteArray stream = packed(sent) + packed(sent);
        for (const qsizetype piece : {qsizetype(1), qsizetype(3), qsizetype(17), stream.size()}) {
            for (qsizetype at = 0; at < stream.size(); at += piece) {
                const QByteArray part = stream.mid(at, piece);
                QVERIFY(fabric.receive(a, bytes(part), 0s));
            }
            QCOMPARE(take(fabric, b), stream);
            QCOMPARE(take(fabric, host), sent + sent);
        }
        QCOMPARE(fabric.droppedFrames(a), 0U);
    }

    // An address can be in another place in each VLAN.
    void vlansAreSeparate()
    {
        FrameSwitch fabric;
        const int a = *fabric.addPort(FrameSwitch::PortKind::Stream);
        const int b = *fabric.addPort(FrameSwitch::PortKind::Stream);
        const int c = *fabric.addPort(FrameSwitch::PortKind::Stream);
        const QByteArray ten = QByteArray::fromHex("8100000a0800");
        const QByteArray twenty = QByteArray::fromHex("810000140800");
        QVERIFY(fabric.receive(a, bytes(packed(frame(Broadcast, StationA, ten))), 0s));
        QVERIFY(fabric.receive(b, bytes(packed(frame(Broadcast, StationA, twenty))), 0s));
        for (const int port : {a, b, c}) {
            (void)take(fabric, port);
        }
        const QByteArray toTen = packed(frame(StationA, StationC, ten));
        const QByteArray toTwenty = packed(frame(StationA, StationC, twenty));
        QVERIFY(fabric.receive(c, bytes(toTen + toTwenty), 0s));
        QCOMPARE(take(fabric, a), toTen);
        QCOMPARE(take(fabric, b), toTwenty);
    }

    // NET-24.
    void accessVlans()
    {
        FrameSwitch fabric;
        const int trunk = *fabric.addPort(FrameSwitch::PortKind::Stream);
        const int a = *fabric.addPort(FrameSwitch::PortKind::Stream, access(30));
        const int b = *fabric.addPort(FrameSwitch::PortKind::Stream, access(30));
        const int other = *fabric.addPort(FrameSwitch::PortKind::Stream, access(40));
        const QByteArray thirty = QByteArray::fromHex("8100001e0800");
        const auto got = [&fabric, trunk, a, b, other] {
            return QList<QByteArray>{take(fabric, trunk), take(fabric, a), take(fabric, b), take(fabric, other)};
        };
        // From an access port: without a tag in its VLAN, with a tag on a trunk.
        QVERIFY(fabric.receive(a, bytes(packed(frame(Broadcast, StationA))), 0s));
        QCOMPARE(got(), (QList<QByteArray>{packed(frame(Broadcast, StationA, thirty)), {}, packed(frame(Broadcast, StationA)), {}}));
        // Back again, to the port where the address is.
        QVERIFY(fabric.receive(trunk, bytes(packed(frame(StationA, StationC, thirty))), 0s));
        QCOMPARE(got(), (QList<QByteArray>{{}, packed(frame(StationA, StationC)), {}, {}}));
        QVERIFY(fabric.receive(b, bytes(packed(frame(StationA, StationB))), 0s));
        QCOMPARE(got(), (QList<QByteArray>{{}, packed(frame(StationA, StationB)), {}, {}}));
        // Nothing else reaches an access port: no tag, only a priority, a service tag, another VLAN.
        for (const char *type : {"0800", "8100e0000800", "88a8001e0800", "8100001f0800"}) {
            QVERIFY(fabric.receive(trunk, bytes(packed(frame(Broadcast, StationC, QByteArray::fromHex(type)))), 0s));
            QCOMPARE(got(), (QList<QByteArray>{{}, {}, {}, {}}));
        }
        // A second tag would bring the frame into another VLAN behind the port that takes the first one off.
        for (const char *type : {"8100001e810000280800", "8100001e88a800280800"}) {
            QVERIFY(fabric.receive(trunk, bytes(packed(frame(Broadcast, StationC, QByteArray::fromHex(type)))), 0s));
            QCOMPARE(got(), (QList<QByteArray>{{}, {}, {}, {}}));
        }
        // The priority in a tag does not matter.
        QVERIFY(fabric.receive(trunk, bytes(packed(frame(Broadcast, StationC, QByteArray::fromHex("8100e0280800")))), 0s));
        QCOMPARE(got(), (QList<QByteArray>{{}, {}, {}, packed(frame(Broadcast, StationC))}));
        // A guest cannot leave its VLAN with a tag of its own.
        QCOMPARE(fabric.droppedFrames(a), 0U);
        QVERIFY(fabric.receive(a, bytes(packed(frame(Broadcast, StationA, QByteArray::fromHex("810000280800"))) + packed(frame(Broadcast, StationA, thirty))), 0s));
        QCOMPARE(got(), (QList<QByteArray>{{}, {}, {}, {}}));
        QCOMPARE(fabric.droppedFrames(a), 2U);
        // NET-18: the largest frame, and the shortest.
        for (const qsizetype size : {qsizetype(9216), qsizetype(0)}) {
            QVERIFY(fabric.receive(a, bytes(packed(frame(Broadcast, StationA, Ipv4, size))), 0s));
            QCOMPARE(got(), (QList<QByteArray>{packed(frame(Broadcast, StationA, thirty, size)), {}, packed(frame(Broadcast, StationA, Ipv4, size)), {}}));
            QVERIFY(fabric.receive(trunk, bytes(packed(frame(StationA, StationC, thirty, size))), 0s));
            QCOMPARE(got(), (QList<QByteArray>{{}, packed(frame(StationA, StationC, Ipv4, size)), {}, {}}));
        }
    }

    // CFG-40: what the application writes is what the switch reads, and nothing else.
    void settingsText_data()
    {
        QTest::addColumn<QByteArray>("text");
        QTest::addColumn<bool>("valid");
        const auto row = [](const char *text, bool valid) {
            QTest::newRow(text) << QByteArray(text) << valid;
        };
        for (const char *text : {"open\n",
                                 "silent\n",
                                 "access 30\n",
                                 "trunk 10,20-30,4094 0\n",
                                 "trunk 10 5\n",
                                 "mirror-vlan 1\n",
                                 "mirror-card 0123456789ab\n",
                                 "open\nto-guest 20 5 15 10000\nfrom-guest 0 0 1000 0\n"}) {
            row(text, true);
        }
        for (const char *text : {"",
                                 "\n",
                                 "open",
                                 "open \n",
                                 "open\n\n",
                                 "Open\n",
                                 "access 0\n",
                                 "access 4095\n",
                                 "access +3\n",
                                 "access 3 4\n",
                                 "trunk 10\n",
                                 "trunk  0\n",
                                 "trunk 30-20 0\n",
                                 "trunk 1,,2 0\n",
                                 "trunk 1-2-3 0\n",
                                 "trunk 0-5 0\n",
                                 "trunk 1-4095 0\n",
                                 "trunk 1 4095\n",
                                 "mirror-card 000000000000\n",
                                 "mirror-card 0123456789AB\n",
                                 "mirror-card 123\n",
                                 "to-guest 1 0 0 0\n",
                                 "open\nto-guest 1 2 0 0\n",
                                 "open\nto-guest 10001 0 0 0\n",
                                 "open\nto-guest 1 0 1001 0\n",
                                 "open\nto-guest 1 0 0 7\n",
                                 "open\nto-guest 1 0 0\n",
                                 "open\nto-guest 1 0 0 99999999999\n",
                                 "open\nto-host 1 0 0 0\n"}) {
            row(text, false);
        }
    }

    void settingsText()
    {
        QFETCH(QByteArray, text);
        QFETCH(bool, valid);
        const std::optional<PortSettings> settings = PortSettings::parse(text.toStdString());
        QCOMPARE(settings.has_value(), valid);
        if (settings) {
            QCOMPARE(QByteArray::fromStdString(settings->toText()), text);
        }
    }

    // NET-34: a list of VLANs with a tag, and one without.
    void trunkWithVlans()
    {
        FrameSwitch fabric;
        const int open = *fabric.addPort(FrameSwitch::PortKind::Stream);
        const int trunk = *fabric.addPort(FrameSwitch::PortKind::Stream, settings("trunk 10,20-30 5\n"));
        const int strict = *fabric.addPort(FrameSwitch::PortKind::Stream, settings("trunk 10 0\n"));
        const int five = *fabric.addPort(FrameSwitch::PortKind::Stream, access(5));
        const auto got = [&fabric, open, trunk, strict, five] {
            return QList<QByteArray>{take(fabric, open), take(fabric, trunk), take(fabric, strict), take(fabric, five)};
        };
        const auto tagged = [](const char *type, const QByteArray &from = StationC, qsizetype size = 46) {
            return packed(frame(Broadcast, from, QByteArray::fromHex(type), size));
        };
        const QByteArray ten = tagged("8100000a0800");
        const QByteArray five5 = tagged("810000050800");
        const QByteArray plain = tagged("0800");

        // To the trunks: what is in the list, and VLAN 5 without its tag.
        QVERIFY(fabric.receive(open, bytes(ten), 0s));
        QCOMPARE(got(), (QList<QByteArray>{{}, ten, ten, {}}));
        QVERIFY(fabric.receive(open, bytes(five5), 0s));
        QCOMPARE(got(), (QList<QByteArray>{{}, plain, {}, plain}));
        // Not in the list, no VLAN at all, only a priority, a service tag of the same number.
        for (const char *type : {"8100001f0800", "0800", "8100e0000800", "88a8000a0800"}) {
            QVERIFY(fabric.receive(open, bytes(tagged(type)), 0s));
            QCOMPARE(got(), (QList<QByteArray>{{}, {}, {}, {}}));
        }

        // From a trunk: without a tag, and with only a priority, it is VLAN 5.
        for (const char *type : {"0800", "8100e0000800"}) {
            QVERIFY(fabric.receive(trunk, bytes(tagged(type)), 0s));
            QCOMPARE(got(), (QList<QByteArray>{five5, {}, {}, plain}));
        }
        QVERIFY(fabric.receive(trunk, bytes(ten), 0s));
        QCOMPARE(got(), (QList<QByteArray>{ten, {}, ten, {}}));
        // It cannot leave its list, and not use the VLAN without a tag with one.
        for (const char *type : {"8100001f0800", "810000050800", "88a8000a0800"}) {
            QVERIFY(fabric.receive(trunk, bytes(tagged(type)), 0s));
            QCOMPARE(got(), (QList<QByteArray>{{}, {}, {}, {}}));
        }
        QCOMPARE(fabric.droppedFrames(trunk), 3U);
        QVERIFY(fabric.receive(strict, bytes(plain), 0s));
        QCOMPARE(got(), (QList<QByteArray>{{}, {}, {}, {}}));
        QCOMPARE(fabric.droppedFrames(strict), 1U);

        // An address behind a trunk that no longer has the VLAN is not reached, and learned again elsewhere.
        QVERIFY(fabric.receive(trunk, bytes(tagged("8100000a0800", StationA)), 0s));
        (void)got();
        fabric.setPortSettings(trunk, settings("trunk 20 0\n"));
        const QByteArray toA = packed(frame(StationA, StationB, QByteArray::fromHex("8100000a0800")));
        QVERIFY(fabric.receive(open, bytes(toA), 0s));
        QCOMPARE(got(), (QList<QByteArray>{{}, {}, toA, {}}));
        // Settings that are not understood: nothing passes.
        fabric.setPortSettings(trunk, settings("silent\n"));
        QVERIFY(fabric.receive(open, bytes(tagged("810000140800")), 0s));
        QVERIFY(fabric.receive(trunk, bytes(tagged("810000140800")), 0s));
        QCOMPARE(got(), (QList<QByteArray>{{}, {}, {}, {}}));
        // NET-18: the largest frame, with the tag added and taken away.
        fabric.setPortSettings(trunk, settings("trunk 10 5\n"));
        QVERIFY(fabric.receive(trunk, bytes(tagged("0800", StationC, 9216)), 0s));
        QCOMPARE(got(), (QList<QByteArray>{tagged("810000050800", StationC, 9216), {}, {}, tagged("0800", StationC, 9216)}));
    }

    // NET-33.
    void mirror()
    {
        FrameSwitch fabric;
        const int a = *fabric.addPort(FrameSwitch::PortKind::Stream, access(30), 0xa);
        const int b = *fabric.addPort(FrameSwitch::PortKind::Stream, access(30), 0xb);
        const int other = *fabric.addPort(FrameSwitch::PortKind::Stream, access(30), 0xc);
        const int ofA = *fabric.addPort(FrameSwitch::PortKind::Stream, settings("mirror-card 00000000000a\n"), 0xd);
        const int ofVlan = *fabric.addPort(FrameSwitch::PortKind::Stream, settings("mirror-vlan 30\n"), 0xe);
        const auto mirrored = [&fabric, a, b, other, ofA, ofVlan] {
            (void)take(fabric, a);
            (void)take(fabric, b);
            (void)take(fabric, other);
            return QList<QByteArray>{take(fabric, ofA), take(fabric, ofVlan)};
        };
        const auto copy = [](const QByteArray &to, const QByteArray &from) {
            return packed(frame(to, from, QByteArray::fromHex("8100001e0800")));
        };
        // Once for each frame, with the tag of the VLAN, in both directions of the card.
        QVERIFY(fabric.receive(a, bytes(packed(frame(Broadcast, StationA))), 0s));
        QCOMPARE(mirrored(), (QList<QByteArray>{copy(Broadcast, StationA), copy(Broadcast, StationA)}));
        QVERIFY(fabric.receive(b, bytes(packed(frame(StationA, StationB))), 0s));
        QCOMPARE(mirrored(), (QList<QByteArray>{copy(StationA, StationB), copy(StationA, StationB)}));
        // What A has no part in.
        QVERIFY(fabric.receive(other, bytes(packed(frame(StationB, StationC))), 0s));
        QCOMPARE(mirrored(), (QList<QByteArray>{{}, copy(StationB, StationC)}));
        // Nothing comes out of a mirror port, and it learns nothing.
        const std::size_t known = fabric.addressCount();
        QVERIFY(fabric.receive(ofA, bytes(packed(frame(Broadcast, QByteArray::fromHex("525400000009")))), 0s));
        QCOMPARE(take(fabric, a) + take(fabric, b) + take(fabric, other), QByteArray());
        QCOMPARE(mirrored(), (QList<QByteArray>{{}, {}}));
        QCOMPARE(fabric.addressCount(), known);
        QCOMPARE(fabric.droppedFrames(ofA), 1U);
    }

    // NET-31, NET-32.
    void badLink()
    {
        const LinkSimulator::Frame large(1000, 0);
        // The delay, and the order with a variation of it.
        LinkSimulator cable(1);
        QVERIFY(!cable.isActive());
        cable.setQuality({.delayMs = 100, .jitterMs = 50});
        LinkSimulator::Time last{};
        for (int i = 0; i < 200; ++i) {
            LinkSimulator::Frame numbered = large;
            numbered.front() = static_cast<std::uint8_t>(i);
            QVERIFY(cable.push(numbered, 1s));
        }
        for (int i = 0; i < 200; ++i) {
            const LinkSimulator::Time due = cable.nextDue().value_or(LinkSimulator::Time{});
            QVERIFY(due >= last && due >= 1050ms && due <= 1150ms);
            QVERIFY(!cable.pop(due - 1ns));
            const std::optional<LinkSimulator::Frame> frame = cable.pop(due);
            QVERIFY(frame && frame->front() == static_cast<std::uint8_t>(i));
            last = due;
        }
        QCOMPARE(cable.queuedBytes(), 0U);

        // 800 kbit/s is 100 frames of 1000 bytes in a second; what waits longer than 200 ms is dropped.
        cable.setQuality({.rateKbit = 800});
        int passed = 0;
        for (int i = 0; i < 1000; ++i) {
            const LinkSimulator::Time now = 10s + (i * 1ms);
            passed += cable.push(large, now) ? 1 : 0;
            while (cable.pop(now)) {
            }
        }
        QVERIFY2(passed >= 118 && passed <= 122, qPrintable(QString::number(passed)));
        // Good again, but the frames of before come first.
        cable.setQuality({});
        QVERIFY(cable.isActive());
        while (cable.pop(20s)) {
        }
        QVERIFY(!cable.isActive());

        // The loss.
        cable.setQuality({.lossPerMille = 100});
        passed = 0;
        for (int i = 0; i < 10000; ++i) {
            passed += cable.push(large, 30s) && cable.pop(30s) ? 1 : 0;
        }
        QVERIFY2(passed > 8800 && passed < 9200, qPrintable(QString::number(passed)));
        cable.setQuality({.lossPerMille = LinkQuality::AllLost});
        QVERIFY(!cable.push(large, 30s));

        // The memory.
        cable.setQuality({.delayMs = LinkQuality::MaxDelayMs});
        while (cable.push(large, 40s)) {
        }
        QVERIFY(cable.queuedBytes() <= LinkSimulator::MaxQueued && cable.queuedBytes() > LinkSimulator::MaxQueued - 2000);
    }

    // The cable in the switch: each direction has its own delay.
    void badLinkOfAPort()
    {
        FrameSwitch fabric;
        const int a = *fabric.addPort(FrameSwitch::PortKind::Stream, settings("open\nto-guest 100 0 0 0\nfrom-guest 30 0 0 0\n"));
        const int b = *fabric.addPort(FrameSwitch::PortKind::Stream);
        const QByteArray question = packed(frame(Broadcast, StationA));
        const QByteArray answer = packed(frame(StationA, StationB));
        QVERIFY(!fabric.nextDue());
        QVERIFY(fabric.receive(a, bytes(question), 1s));
        QCOMPARE(take(fabric, b), QByteArray());
        QCOMPARE(fabric.nextDue().value_or(0s), 1030ms);
        fabric.advance(1029ms);
        QCOMPARE(take(fabric, b), QByteArray());
        fabric.advance(1030ms);
        QCOMPARE(take(fabric, b), question);
        QVERIFY(fabric.receive(b, bytes(answer), 1030ms));
        QCOMPARE(fabric.nextDue().value_or(0s), 1130ms);
        fabric.advance(1130ms);
        QCOMPARE(take(fabric, a), answer);
        // All lost, from now on.
        fabric.setPortSettings(a, settings("open\nfrom-guest 0 0 1000 0\n"));
        QVERIFY(fabric.receive(a, bytes(question), 2s));
        QVERIFY(!fabric.nextDue());
        QCOMPARE(take(fabric, b), QByteArray());
        QCOMPARE(fabric.droppedFrames(a), 1U);
    }

    // NET-19.
    void badInput()
    {
        FrameSwitch fabric;
        const int a = *fabric.addPort(FrameSwitch::PortKind::Stream);
        const int b = *fabric.addPort(FrameSwitch::PortKind::Stream);
        // Too large or too short frames are dropped, and what follows is understood.
        const QByteArray good = packed(frame(StationB, StationA));
        QVERIFY(fabric.receive(a, bytes(packed(frame(StationB, StationA, Ipv4, 60000)) + packed("short") + good), 0s));
        QCOMPARE(take(fabric, b), good);
        QCOMPARE(fabric.droppedFrames(a), 2U);
        // No frame at all.
        QVERIFY(!fabric.receive(a, bytes(QByteArray(4, '\0')), 0s));
        QVERIFY(!fabric.receive(b, bytes(QByteArray("GET / HTTP/1.1")), 0s));
    }

    void slowReceiver()
    {
        FrameSwitch fabric;
        const int a = *fabric.addPort(FrameSwitch::PortKind::Stream);
        const int slow = *fabric.addPort(FrameSwitch::PortKind::Stream);
        const int quick = *fabric.addPort(FrameSwitch::PortKind::Stream);
        const QByteArray large = packed(frame(Broadcast, StationA, Ipv4, 9000));
        const int count = 1000;
        for (int i = 0; i < count; ++i) {
            QVERIFY(fabric.receive(a, bytes(large), 0s));
            QCOMPARE(take(fabric, quick), large);
        }
        QVERIFY(fabric.pending(slow).size() <= FrameSwitch::MaxQueued);
        QVERIFY(fabric.droppedFrames(slow) > 0);
        QCOMPARE(fabric.droppedFrames(quick), 0U);
        // What it did get is complete, also when it is read in odd pieces.
        QByteArray got;
        while (!fabric.pending(slow).empty()) {
            const FrameSwitch::Bytes data = fabric.pending(slow);
            const std::size_t piece = std::min<std::size_t>(data.size(), 70001);
            got.append(reinterpret_cast<const char *>(data.data()), static_cast<qsizetype>(piece));
            fabric.consume(slow, piece);
        }
        const auto kept = count - static_cast<qsizetype>(fabric.droppedFrames(slow));
        QCOMPARE(got.size(), kept * large.size());
        QVERIFY(got == large.repeated(kept));
    }

    void limits()
    {
        FrameSwitch fabric;
        const int a = *fabric.addPort(FrameSwitch::PortKind::Stream);
        const int b = *fabric.addPort(FrameSwitch::PortKind::Stream);
        for (int i = 0; i < 5000; ++i) {
            QByteArray station(6, '\x02');
            qToBigEndian(i, station.data() + 2);
            QVERIFY(fabric.receive(a, bytes(packed(frame(Broadcast, station))), 0s));
            (void)take(fabric, b);
        }
        QCOMPARE(fabric.addressCount(), FrameSwitch::MaxAddresses);
        // The other port still has room of its own.
        QVERIFY(fabric.receive(b, bytes(packed(frame(Broadcast, StationB))), 0s));
        QCOMPARE(fabric.addressCount(), FrameSwitch::MaxAddresses + 1);
        while (fabric.portCount() < FrameSwitch::MaxPorts) {
            QVERIFY(fabric.addPort(FrameSwitch::PortKind::Stream).has_value());
        }
        QVERIFY(!fabric.addPort(FrameSwitch::PortKind::Stream).has_value());
        fabric.removePort(a);
        QCOMPARE(fabric.addPort(FrameSwitch::PortKind::Stream).value_or(-1), a);
    }

    // The program itself, with connections as QEMU makes them.
    void program()
    {
        const QTemporaryDir folder;
        const QString path = folder.filePath(u"lab.sock"_s);
        QProcess process;
        process.setProcessChannelMode(QProcess::ForwardedChannels);
        process.start(QStringLiteral(PVM_SWITCH_BINARY), {path});
        QTRY_VERIFY(QFileInfo::exists(path));
        // NET-20.
        QVERIFY(!(QFile::permissions(path) & (QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther)));

        QLocalSocket a;
        QLocalSocket b;
        QLocalSocket bad;
        for (QLocalSocket *socket : {&a, &b, &bad}) {
            socket->connectToServer(path);
            QVERIFY(socket->waitForConnected());
        }
        // Each has to be known to the switch before frames for all can reach it.
        const QByteArray hello = packed(frame(Broadcast, StationA));
        QTRY_VERIFY(a.write(hello) == hello.size() && a.flush() && b.waitForReadyRead(100) && bad.waitForReadyRead(100));
        QTest::qWait(50);
        b.readAll();
        const QByteArray large = packed(frame(StationA, StationB, Ipv4, 9000)).repeated(200);
        b.write(large);
        QByteArray got;
        const auto complete = [&a, &got, &large] {
            got += a.readAll();
            return got.size() >= large.size();
        };
        QTRY_VERIFY_WITH_TIMEOUT(complete(), 10000);
        QVERIFY(got == large);

        // NET-24: a VLAN that is asked for while the program runs. Names that are not one are ignored.
        for (const char *name : {"lab.v0", "lab.v4095", "lab.v030", "lab.vx", "lab.v30"}) {
            QFile request(folder.filePath(QString::fromLatin1(name)));
            QVERIFY(request.open(QIODevice::WriteOnly));
        }
        const QString vlanPath = folder.filePath(u"lab.v30.sock"_s);
        QTRY_VERIFY(QFileInfo::exists(vlanPath));
        QVERIFY(!(QFile::permissions(vlanPath) & (QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther)));
        QCOMPARE(QDir(folder.path()).entryList({u"*.sock"_s}, QDir::System | QDir::Files).size(), 3);
        QLocalSocket access;
        access.connectToServer(vlanPath);
        QVERIFY(access.waitForConnected());
        const QByteArray plain = packed(frame(Broadcast, StationC));
        access.write(plain);
        const QByteArray tagged = packed(frame(Broadcast, StationC, QByteArray::fromHex("8100001e0800")));
        QTRY_COMPARE(b.bytesAvailable(), tagged.size());
        QCOMPARE(b.readAll(), tagged);
        QTRY_COMPARE(a.bytesAvailable(), tagged.size());
        a.readAll();

        bad.write("nonsense, and not a frame");
        QVERIFY(bad.waitForDisconnected(5000));
        const QByteArray last = packed(frame(StationB, StationA));
        a.write(last);
        QTRY_COMPARE(b.bytesAvailable(), last.size());
        QCOMPARE(b.readAll(), last);

        process.terminate();
        QVERIFY(process.waitForFinished(5000));
        QCOMPARE(process.exitStatus(), QProcess::NormalExit);
        QCOMPARE(process.exitCode(), 0);
        QVERIFY(!QFileInfo::exists(path) && !QFileInfo::exists(vlanPath));
    }

    // Cards with a socket of their own, and settings that change while the program runs.
    void programCards()
    {
        const QTemporaryDir folder;
        const QString path = folder.filePath(u"lab.sock"_s);
        const auto write = [&folder](const QString &name, const QByteArray &text) {
            QSaveFile file(folder.filePath(name));
            return file.open(QIODevice::WriteOnly) && file.write(text) == text.size() && file.commit();
        };
        // One from before the start.
        QVERIFY(write(u"lab.c00000000000a"_s, "access 30\n"));
        QProcess process;
        process.setProcessChannelMode(QProcess::ForwardedChannels);
        process.start(QStringLiteral(PVM_SWITCH_BINARY), {path});
        const QString pathA = folder.filePath(u"lab.c00000000000a.sock"_s);
        const QString pathB = folder.filePath(u"lab.c00000000000b.sock"_s);
        QTRY_VERIFY(QFileInfo::exists(path) && QFileInfo::exists(pathA));
        QVERIFY(write(u"lab.c00000000000b"_s, "access 40\n") && write(u"lab.c0"_s, "open\n") && write(u"lab.c00000000000B"_s, "open\n"));
        QTRY_VERIFY(QFileInfo::exists(pathB));
        QCOMPARE(QDir(folder.path()).entryList({u"*.sock"_s}, QDir::System | QDir::Files).size(), 4);

        QLocalSocket a;
        QLocalSocket b;
        a.connectToServer(pathA);
        b.connectToServer(pathB);
        QVERIFY(a.waitForConnected() && b.waitForConnected());
        const QByteArray hello = packed(frame(Broadcast, StationA));
        // USE-5: whoever connects gets the counters of the cards, and nothing else.
        const QString countersPath = folder.filePath(u"lab.counters.sock"_s);
        QVERIFY(!(QFile::permissions(countersPath) & (QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther)));
        // What somebody sends is thrown away. It can cost the answer, because the system then reports a reset.
        QLocalSocket talker;
        talker.connectToServer(countersPath);
        talker.write("anything");
        const auto counters = [&countersPath] {
            QLocalSocket socket;
            socket.connectToServer(countersPath);
            if (socket.state() != QLocalSocket::UnconnectedState) {
                socket.waitForDisconnected(5000);
            }
            return socket.readAll();
        };
        QTRY_COMPARE(counters(), "00000000000a 0 0\n00000000000b 0 0\n");
        const auto arrives = [&a, &b, &hello] {
            b.readAll();
            a.write(hello);
            a.flush();
            return b.waitForReadyRead(100);
        };
        // Another VLAN, then the same one without a new connection, then a file that is wrong.
        QVERIFY(!arrives());
        QVERIFY(write(u"lab.c00000000000b"_s, "access 30\n"));
        QTRY_VERIFY(arrives());
        const QByteArrayList lines = counters().split('\n');
        QCOMPARE(lines.size(), 3);
        // Without the length in front. The first frame was for another VLAN.
        const qsizetype size = hello.size() - 4;
        QVERIFY(lines.at(0).split(' ').at(1).toLongLong() >= 2 * size);
        QCOMPARE(lines.at(0).split(' ').at(2), "0");
        QVERIFY(lines.at(1).startsWith("00000000000b 0 ") && lines.at(1).split(' ').at(2).toLongLong() >= size);
        QVERIFY(write(u"lab.c00000000000b"_s, "access thirty\n"));
        QTRY_VERIFY(!arrives());

        // A delay of 300 ms.
        QVERIFY(write(u"lab.c00000000000b"_s, "access 30\nto-guest 300 0 0 0\n"));
        const auto arrivesLate = [&a, &b, &hello] {
            a.write(hello);
            a.flush();
            return b.waitForReadyRead(1000);
        };
        QTRY_VERIFY(arrivesLate());
        QTest::qWait(500);
        b.readAll();
        QElapsedTimer timer;
        timer.start();
        a.write(hello);
        QVERIFY(a.flush() && b.waitForReadyRead(5000));
        QVERIFY2(timer.elapsed() >= 295, qPrintable(QString::number(timer.elapsed())));

        // A new connection of the same card takes the place of the old one.
        QLocalSocket again;
        again.connectToServer(pathA);
        QVERIFY(again.waitForConnected());
        QVERIFY(a.state() == QLocalSocket::UnconnectedState || a.waitForDisconnected(5000));
        // The card is gone from the VM.
        QVERIFY(QFile::remove(folder.filePath(u"lab.c00000000000a"_s)));
        QTRY_VERIFY(!QFileInfo::exists(pathA));
        process.terminate();
        QVERIFY(process.waitForFinished(5000));
        QCOMPARE(process.exitCode(), 0);
        QVERIFY(!QFileInfo::exists(pathB) && !QFileInfo::exists(countersPath));
    }

    void programRefuses()
    {
        const QTemporaryDir folder;
        const auto run = [](const QStringList &arguments) {
            QProcess process;
            process.start(QStringLiteral(PVM_SWITCH_BINARY), arguments);
            process.waitForFinished(5000);
            return process.exitCode();
        };
        QCOMPARE(run({}), 64);
        QCOMPARE(run({folder.filePath(u"a.sock"_s), u"--tap"_s, u"pvmnotthere"_s}), 70);
        QCOMPARE(run({folder.filePath(QString(200, u'x'))}), 70);
        // It never removes a file that is not a socket.
        QFile file(folder.filePath(u"file"_s));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(run({file.fileName()}), 70);
        QVERIFY(file.exists());
    }
};

QTEST_GUILESS_MAIN(SwitchTest)

#include "switchtest.moc"
