// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "launcher/agentrelay.h"
#include "launcher/agentstream.h"

#include <QLocalSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QtEndian>

using namespace PlasmaVm;
using namespace Qt::StringLiterals;

namespace
{

QByteArray word(quint32 value)
{
    QByteArray bytes(4, '\0');
    qToLittleEndian(value, bytes.data());
    return bytes;
}

/// A message in chunks of at most @p chunk bytes.
QByteArray message(const QByteArray &data, qsizetype chunk = 2048)
{
    const QByteArray whole = word(1) + word(4) + QByteArray(8, '\0') + word(static_cast<quint32>(data.size())) + data;
    QByteArray result;
    for (qsizetype i = 0; i < whole.size(); i += chunk) {
        const QByteArray part = whole.mid(i, chunk);
        result += word(1) + word(static_cast<quint32>(part.size())) + part;
    }
    return result;
}

std::span<const std::uint8_t> bytes(const QByteArray &data)
{
    return {reinterpret_cast<const std::uint8_t *>(data.constData()), static_cast<std::size_t>(data.size())};
}

/// The relay in a thread of its own. QEMU is a socket of the test.
class Running
{
public:
    Running()
        : m_thread(QThread::create([this] {
            result = runAgentRelay(vmPath.toLocal8Bit().constData(), path.toLocal8Bit().constData());
        }))
    {
        m_thread->start();
        (void)QTest::qWaitFor([this] {
            return QFile::exists(path);
        });
        vm.connectToServer(vmPath);
    }
    ~Running()
    {
        vm.abort();
        m_thread->wait();
    }
    Q_DISABLE_COPY_MOVE(Running)

    bool ends()
    {
        vm.disconnectFromServer();
        return m_thread->wait(5000);
    }

    QTemporaryDir folder;
    QString vmPath = folder.filePath(u"vm.sock"_s);
    QString path = folder.filePath(u"app.sock"_s);
    QLocalSocket vm;
    int result = -1;

private:
    std::unique_ptr<QThread> m_thread;
};

} // namespace

class RelayTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void messages_data()
    {
        QTest::addColumn<QByteArray>("data");
        QTest::newRow("empty") << message({});
        QTest::newRow("short") << message("text");
        QTest::newRow("several chunks") << message(QByteArray(5000, 'x'));
        QTest::newRow("header in two chunks") << message("text", 7);
    }

    // However a message arrives, its end is known; and from every place in it, the end can be reached.
    void messages()
    {
        QFETCH(QByteArray, data);
        AgentStream whole;
        whole.receive(bytes(data + data));
        QVERIFY(whole.isBetweenMessages());
        AgentStream stream;
        for (qsizetype i = 0; i < data.size(); ++i) {
            QCOMPARE(stream.isBetweenMessages(), i == 0);
            AgentStream cut = stream;
            for (int steps = 0; !cut.isBetweenMessages(); ++steps) {
                QVERIFY(steps < 20);
                const std::vector<std::uint8_t> rest = cut.completion();
                QVERIFY(!rest.empty());
                cut.receive(rest);
            }
            stream.receive(bytes(data.mid(i, 1)));
        }
        QVERIFY(stream.isBetweenMessages());
        QVERIFY(stream.completion().empty());
    }

    void nonsense()
    {
        AgentStream stream;
        stream.receive(bytes(word(3) + word(10) + "x"));
        QVERIFY(stream.isBetweenMessages());
        stream.receive(bytes(word(1) + word(2049) + "x"));
        QVERIFY(stream.isBetweenMessages());
        stream.receive(bytes(word(1) + word(21) + QByteArray(16, '\0') + word(AgentStream::MaxMessage + 1) + "x"));
        QVERIFY(stream.isBetweenMessages());
    }

    // AGT-3: the application comes and goes, and QEMU stays connected.
    void comesAndGoes()
    {
        Running relay;
        QVERIFY(relay.vm.waitForConnected());
        const QByteArray lost = message("nobody hears this");
        relay.vm.write(lost);
        QVERIFY(relay.vm.waitForBytesWritten());
        QTest::qWait(100);
        for (int i = 0; i < 3; ++i) {
            QLocalSocket application;
            application.connectToServer(relay.path);
            QVERIFY(application.waitForConnected());
            const QByteArray question = message(QByteArray(100000, static_cast<char>('a' + i)));
            application.write(question);
            QByteArray there;
            QTRY_COMPARE((there += relay.vm.readAll()).size(), question.size());
            QCOMPARE(there, question);
            const QByteArray answer = message("answer");
            relay.vm.write(answer);
            QByteArray here;
            QTRY_COMPARE((here += application.readAll()).size(), answer.size());
            QCOMPARE(here, answer);
        }
        QVERIFY(relay.vm.state() == QLocalSocket::ConnectedState);
        QVERIFY(relay.ends());
        QCOMPARE(relay.result, 0);
    }

    // The next one begins with a whole message, whatever the one before left behind.
    void goesInTheMiddle()
    {
        Running relay;
        QVERIFY(relay.vm.waitForConnected());
        const QByteArray large = message(QByteArray(200000, 'x'));
        {
            QLocalSocket application;
            application.connectToServer(relay.path);
            QVERIFY(application.waitForConnected());
            application.write(large.first(50001));
            QVERIFY(application.waitForBytesWritten());
            application.disconnectFromServer();
        }
        QLocalSocket next;
        next.connectToServer(relay.path);
        QVERIFY(next.waitForConnected());
        const QByteArray after = message("after");
        next.write(after);
        QByteArray there;
        QTRY_VERIFY((there += relay.vm.readAll()).endsWith(after));
        QCOMPARE(there.first(50001), large.first(50001));
        AgentStream stream;
        stream.receive(bytes(there.chopped(after.size())));
        QVERIFY(stream.isBetweenMessages());
    }

    void comesInTheMiddle()
    {
        Running relay;
        QVERIFY(relay.vm.waitForConnected());
        const QByteArray first = message(QByteArray(3000, 'x'));
        const QByteArray second = message("second");
        relay.vm.write(first.first(1000));
        QVERIFY(relay.vm.waitForBytesWritten());
        QTest::qWait(100);
        QLocalSocket application;
        application.connectToServer(relay.path);
        QVERIFY(application.waitForConnected());
        QTest::qWait(100);
        relay.vm.write(first.sliced(1000) + second);
        QByteArray here;
        QTRY_COMPARE((here += application.readAll()).size(), second.size());
        QCOMPARE(here, second);
    }

    // A guest that does not read holds nothing up but its own messages.
    void guestDoesNotRead()
    {
        Running relay;
        relay.vm.setReadBufferSize(1);
        QVERIFY(relay.vm.waitForConnected());
        QLocalSocket application;
        application.connectToServer(relay.path);
        QVERIFY(application.waitForConnected());
        application.write(QByteArray(16, '\0') + message(QByteArray(4000000, 'x')));
        QTest::qWait(200);
        QVERIFY(application.bytesToWrite() > 0);
        const QByteArray answer = message("answer");
        relay.vm.write(answer);
        QByteArray here;
        QTRY_COMPARE((here += application.readAll()).size(), answer.size());
        application.abort();
        QVERIFY(relay.ends());
    }

    void cannotListen()
    {
        const QTemporaryDir folder;
        const QByteArray missing = folder.filePath(u"no/such.sock"_s).toLocal8Bit();
        const QByteArray fine = folder.filePath(u"fine.sock"_s).toLocal8Bit();
        QCOMPARE(runAgentRelay(missing.constData(), fine.constData()), 1);
        QCOMPARE(runAgentRelay(fine.constData(), missing.constData()), 1);
        QCOMPARE(runAgentRelay(fine.constData(), QByteArray(200, 'x').constData()), 1);
    }
};

QTEST_GUILESS_MAIN(RelayTest)

#include "relaytest.moc"
