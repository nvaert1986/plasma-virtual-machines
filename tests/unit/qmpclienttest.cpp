// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "qmp/qmpclient.h"

#include <QFile>
#include <QJsonDocument>
#include <QTemporaryFile>
#include <QTest>

#include <array>
#include <cstring>
#include <functional>
#include <sys/socket.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;

namespace
{

const QByteArray Greeting = R"({"QMP": {"version": {"qemu": {"micro": 3, "minor": 2, "major": 10}, "package": ""}, "capabilities": []}})"
                            "\r\n";

void sendRaw(int descriptor, const QByteArray &data)
{
    qsizetype sent = 0;
    while (sent < data.size()) {
        const ssize_t count = ::send(descriptor, data.constData() + sent, static_cast<std::size_t>(data.size() - sent), MSG_NOSIGNAL);
        if (count <= 0) {
            return;
        }
        sent += count;
    }
}

void sendLine(int descriptor, const QByteArray &line)
{
    if (line.endsWith('\n')) {
        sendRaw(descriptor, line);
    } else {
        sendRaw(descriptor, line + QByteArray("\r\n"));
    }
}

/// Reads one line. Returns an empty array when the peer closed the connection.
QByteArray readLine(int descriptor)
{
    QByteArray line;
    char byte = 0;
    while (::recv(descriptor, &byte, 1, 0) == 1) {
        if (byte == '\n') {
            return line.trimmed();
        }
        line.append(byte);
    }
    return {};
}

qint64 idOf(const QByteArray &line)
{
    return QJsonDocument::fromJson(line).object().value("id"_L1).toInteger(-1);
}

QString commandOf(const QByteArray &line)
{
    return QJsonDocument::fromJson(line).object().value("execute"_L1).toString();
}

QByteArray reply(qint64 id, const QByteArray &value = "{}")
{
    return "{\"return\": " + value + ", \"id\": " + QByteArray::number(id) + "}";
}

/// Sends the greeting and answers the capability negotiation, as QEMU does.
bool serveHandshake(int descriptor)
{
    sendLine(descriptor, Greeting);
    const QByteArray line = readLine(descriptor);
    if (commandOf(line) != u"qmp_capabilities"_s) {
        return false;
    }
    sendLine(descriptor, reply(idOf(line)));
    return true;
}

/// A scripted QMP peer on one end of a socket pair, running in its own thread.
class FakeQemu
{
public:
    explicit FakeQemu(std::function<void(int)> script)
    {
        std::array<int, 2> pair{-1, -1};
        if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair.data()) != 0) {
            return;
        }
        m_clientEnd = pair.at(0);
        m_thread = std::thread([descriptor = pair.at(1), script = std::move(script)] {
            script(descriptor);
            ::close(descriptor);
        });
    }

    ~FakeQemu()
    {
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }

    FakeQemu(const FakeQemu &) = delete;
    FakeQemu &operator=(const FakeQemu &) = delete;

    /// The client's end of the pair; ownership passes to the caller.
    [[nodiscard]] UnixSocket takeClientSocket()
    {
        return UnixSocket::adopt(std::exchange(m_clientEnd, -1));
    }

private:
    int m_clientEnd = -1;
    std::thread m_thread;
};

} // namespace

class QmpClientTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    // QMP-1.
    void handshakeAndCommand()
    {
        FakeQemu qemu([](int descriptor) {
            if (!serveHandshake(descriptor)) {
                return;
            }
            const QByteArray line = readLine(descriptor);
            if (commandOf(line) == u"query-status"_s) {
                sendLine(descriptor, reply(idOf(line), R"({"status": "running", "running": true})"));
            }
        });
        Result<QmpClient> client = QmpClient::overSocket(qemu.takeClientSocket(), 3000);
        QVERIFY2(client.has_value(), qPrintable(client ? QString() : client.error().fullText()));
        QCOMPARE(client->qemuVersion(), QVersionNumber(10, 2, 3));
        const Result<QJsonValue> status = client->execute(u"query-status"_s);
        QVERIFY(status.has_value());
        QVERIFY(status->toObject().value("running"_L1).toBool());
    }

    // Events arriving between a command and its reply are kept, in order.
    void eventsAreCollected()
    {
        FakeQemu qemu([](int descriptor) {
            if (!serveHandshake(descriptor)) {
                return;
            }
            const QByteArray line = readLine(descriptor);
            sendLine(descriptor, R"({"event": "STOP", "timestamp": {"seconds": 1, "microseconds": 0}})");
            sendLine(descriptor, R"({"event": "RESUME", "data": {"x": 1}})");
            sendLine(descriptor, reply(idOf(line)));
        });
        Result<QmpClient> client = QmpClient::overSocket(qemu.takeClientSocket(), 3000);
        QVERIFY(client.has_value());
        QVERIFY(client->execute(u"cont"_s).has_value());
        const QList<QmpEvent> events = client->takeEvents();
        QCOMPARE(events.size(), 2);
        QCOMPARE(events.at(0).name, u"STOP"_s);
        QCOMPARE(events.at(1).name, u"RESUME"_s);
        QCOMPARE(events.at(1).data.value("x"_L1).toInt(), 1);
        QVERIFY(client->takeEvents().isEmpty());
    }

    // QMP-2.
    void errorReplyBecomesAnError()
    {
        FakeQemu qemu([](int descriptor) {
            if (!serveHandshake(descriptor)) {
                return;
            }
            const QByteArray line = readLine(descriptor);
            sendLine(descriptor, "{\"id\": " + QByteArray::number(idOf(line)) + R"(, "error": {"class": "DeviceNotFound", "desc": "Device 'x' not found"}})");
        });
        Result<QmpClient> client = QmpClient::overSocket(qemu.takeClientSocket(), 3000);
        QVERIFY(client.has_value());
        const Result<QJsonValue> result = client->execute(u"device_del"_s, QJsonObject{{u"id"_s, u"x"_s}});
        QVERIFY(!result.has_value());
        QCOMPARE(result.error().code, ErrorCode::Failure);
        QVERIFY(result.error().message.contains(u"Device 'x' not found"_s));
        QCOMPARE(result.error().details, QStringList{u"DeviceNotFound"_s});
    }

    void repliesToOtherCommandsAreSkipped()
    {
        FakeQemu qemu([](int descriptor) {
            if (!serveHandshake(descriptor)) {
                return;
            }
            const QByteArray line = readLine(descriptor);
            sendLine(descriptor, reply(9999, "\"stale\""));
            sendLine(descriptor, reply(idOf(line), "\"fresh\""));
        });
        Result<QmpClient> client = QmpClient::overSocket(qemu.takeClientSocket(), 3000);
        QVERIFY(client.has_value());
        const Result<QJsonValue> result = client->execute(u"query-name"_s);
        QVERIFY(result.has_value());
        QCOMPARE(result->toString(), u"fresh"_s);
    }

    void timeout()
    {
        FakeQemu qemu([](int descriptor) {
            if (!serveHandshake(descriptor)) {
                return;
            }
            // Read the command and never answer; end when the client gives up and closes.
            (void)readLine(descriptor);
            (void)readLine(descriptor);
        });
        {
            Result<QmpClient> client = QmpClient::overSocket(qemu.takeClientSocket(), 3000);
            QVERIFY(client.has_value());
            const Result<QJsonValue> result = client->execute(u"query-status"_s, {}, 200);
            QVERIFY(!result.has_value());
            QCOMPARE(result.error().code, ErrorCode::Timeout);
        }
    }

    // QMP-4: a lost connection is reported as such.
    void closedConnection()
    {
        FakeQemu qemu([](int descriptor) {
            if (!serveHandshake(descriptor)) {
                return;
            }
            (void)readLine(descriptor);
        });
        Result<QmpClient> client = QmpClient::overSocket(qemu.takeClientSocket(), 3000);
        QVERIFY(client.has_value());
        const Result<QJsonValue> result = client->execute(u"quit"_s, {}, 3000);
        QVERIFY(!result.has_value());
        QCOMPARE(result.error().code, ErrorCode::Io);
    }

    void waitForCloseSeesTheEnd()
    {
        FakeQemu qemu([](int descriptor) {
            if (!serveHandshake(descriptor)) {
                return;
            }
            const QByteArray line = readLine(descriptor);
            sendLine(descriptor, reply(idOf(line)));
            sendLine(descriptor, R"({"event": "SHUTDOWN", "data": {"guest": true, "reason": "guest-shutdown"}})");
        });
        Result<QmpClient> client = QmpClient::overSocket(qemu.takeClientSocket(), 3000);
        QVERIFY(client.has_value());
        QVERIFY(client->execute(u"system_powerdown"_s).has_value());
        const Result<bool> closed = client->waitForClose(3000);
        QVERIFY(closed.has_value());
        QVERIFY(*closed);
        const QList<QmpEvent> events = client->takeEvents();
        QCOMPARE(events.size(), 1);
        QCOMPARE(events.at(0).name, u"SHUTDOWN"_s);
    }

    void waitForCloseTimesOut()
    {
        FakeQemu qemu([](int descriptor) {
            if (!serveHandshake(descriptor)) {
                return;
            }
            (void)readLine(descriptor);
        });
        {
            Result<QmpClient> client = QmpClient::overSocket(qemu.takeClientSocket(), 3000);
            QVERIFY(client.has_value());
            const Result<bool> closed = client->waitForClose(150);
            QVERIFY(closed.has_value());
            QVERIFY(!*closed);
        }
    }

    // QMP-3: whatever the peer sends, the client fails cleanly.
    void garbageFromThePeer_data()
    {
        QTest::addColumn<QByteArray>("bytes");
        QTest::addColumn<bool>("afterHandshake");
        QTest::newRow("no greeting, text") << QByteArray("SSH-2.0-OpenSSH\r\n") << false;
        QTest::newRow("no greeting, json") << QByteArray("{\"return\": {}}\r\n") << false;
        QTest::newRow("no greeting, binary") << QByteArray("\x00\x01\x02\xff\n", 5) << false;
        QTest::newRow("reply is text") << QByteArray("garbage\r\n") << true;
        QTest::newRow("reply is array") << QByteArray("[]\r\n") << true;
        QTest::newRow("reply is second greeting") << Greeting << true;
        QTest::newRow("reply is unknown object") << QByteArray("{\"x\": 1}\r\n") << true;
    }

    void garbageFromThePeer()
    {
        QFETCH(QByteArray, bytes);
        QFETCH(bool, afterHandshake);
        FakeQemu qemu([bytes, afterHandshake](int descriptor) {
            if (afterHandshake) {
                if (!serveHandshake(descriptor)) {
                    return;
                }
                (void)readLine(descriptor);
            }
            sendLine(descriptor, bytes);
        });
        Result<QmpClient> client = QmpClient::overSocket(qemu.takeClientSocket(), 2000);
        if (!afterHandshake) {
            QVERIFY(!client.has_value());
            QCOMPARE(client.error().code, ErrorCode::Protocol);
            return;
        }
        QVERIFY(client.has_value());
        const Result<QJsonValue> result = client->execute(u"query-status"_s, {}, 2000);
        QVERIFY(!result.has_value());
        QCOMPARE(result.error().code, ErrorCode::Protocol);
    }

    void oversizedMessage()
    {
        FakeQemu qemu([](int descriptor) {
            if (!serveHandshake(descriptor)) {
                return;
            }
            (void)readLine(descriptor);
            // More than the limit, with no line end.
            const QByteArray chunk(1024 * 1024, 'a');
            for (int i = 0; i < 18; ++i) {
                sendRaw(descriptor, chunk);
            }
        });
        Result<QmpClient> client = QmpClient::overSocket(qemu.takeClientSocket(), 3000);
        QVERIFY(client.has_value());
        const Result<QJsonValue> result = client->execute(u"query-status"_s, {}, 10000);
        QVERIFY(!result.has_value());
        QCOMPARE(result.error().code, ErrorCode::Protocol);
    }

    // QMP-5: a file descriptor travels with a command.
    void descriptorPassing()
    {
        QTemporaryFile file;
        QVERIFY(file.open());
        struct stat expected {};
        QCOMPARE(::fstat(file.handle(), &expected), 0);

        bool sameFile = false;
        {
            FakeQemu qemu([&sameFile, expected](int descriptor) {
                if (!serveHandshake(descriptor)) {
                    return;
                }
                // Receive the first bytes of the command together with the descriptor.
                std::array<char, 256> data{};
                alignas(cmsghdr) std::array<char, CMSG_SPACE(sizeof(int))> control{};
                iovec part{};
                part.iov_base = data.data();
                part.iov_len = 1;
                msghdr message{};
                message.msg_iov = &part;
                message.msg_iovlen = 1;
                message.msg_control = control.data();
                message.msg_controllen = control.size();
                if (::recvmsg(descriptor, &message, MSG_CMSG_CLOEXEC) != 1) {
                    return;
                }
                for (cmsghdr *header = CMSG_FIRSTHDR(&message); header != nullptr; header = CMSG_NXTHDR(&message, header)) {
                    if (header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_RIGHTS) {
                        int received = -1;
                        std::memcpy(&received, CMSG_DATA(header), sizeof(int));
                        struct stat actual {};
                        if (::fstat(received, &actual) == 0) {
                            sameFile = actual.st_ino == expected.st_ino && actual.st_dev == expected.st_dev;
                        }
                        ::close(received);
                    }
                }
                QByteArray line(1, data.at(0));
                line += readLine(descriptor);
                sendLine(descriptor, reply(idOf(line)));
            });
            Result<QmpClient> client = QmpClient::overSocket(qemu.takeClientSocket(), 3000);
            QVERIFY(client.has_value());
            const std::array<int, 1> descriptors{file.handle()};
            const Result<QJsonValue> result = client->execute(u"getfd"_s, QJsonObject{{u"fdname"_s, u"test"_s}}, 3000, descriptors);
            QVERIFY2(result.has_value(), qPrintable(result ? QString() : result.error().fullText()));
        }
        QVERIFY2(sameFile, "the peer did not receive the same file");
    }

    void connectToMissingSocket()
    {
        const Result<QmpClient> client = QmpClient::connectTo(u"/nonexistent/plasma-vm-test.sock"_s, 500);
        QVERIFY(!client.has_value());
        QCOMPARE(client.error().code, ErrorCode::NotFound);
    }

    void socketPathTooLong()
    {
        const Result<UnixSocket> socket = UnixSocket::connectTo(u"/tmp/"_s + QString(200, u'x'), 500);
        QVERIFY(!socket.has_value());
    }
};

QTEST_GUILESS_MAIN(QmpClientTest)

#include "qmpclienttest.moc"
