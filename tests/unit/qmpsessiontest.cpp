// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "qmp/qmpsession.h"

#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;

namespace
{

/// A minimal QMP server living in the test's own event loop. It answers the capability
/// negotiation and `query-name`, refuses `bad`, and never answers `silent`.
class FakeMonitor : public QObject
{
public:
    explicit FakeMonitor(const QString &path)
        : m_path(path)
    {
        connect(&m_server, &QLocalServer::newConnection, this, [this] {
            m_client = m_server.nextPendingConnection();
            connect(m_client, &QLocalSocket::readyRead, this, &FakeMonitor::answer);
            write(R"({"QMP": {"version": {"qemu": {"micro": 0, "minor": 2, "major": 10}, "package": ""}, "capabilities": []}})");
        });
    }

    bool listen()
    {
        QLocalServer::removeServer(m_path);
        return m_server.listen(m_path);
    }

    void write(const QByteArray &line)
    {
        m_client->write(line + QByteArray("\r\n"));
        m_client->flush();
    }

    void hangUp()
    {
        m_client->abort();
        m_client->deleteLater();
        m_client = nullptr;
    }

    void close()
    {
        hangUp();
        m_server.close();
    }

private:
    void answer()
    {
        while (m_client != nullptr && m_client->canReadLine()) {
            const QJsonObject command = QJsonDocument::fromJson(m_client->readLine()).object();
            const QByteArray id = QByteArray::number(command.value("id"_L1).toInteger());
            const QString name = command.value("execute"_L1).toString();
            if (name == u"bad"_s) {
                write("{\"id\": " + id + R"(, "error": {"class": "CommandNotFound", "desc": "no such command"}})");
            } else if (name != u"silent"_s) {
                write("{\"id\": " + id + ", \"return\": {\"name\": \"fake\"}}");
            }
        }
    }

    QString m_path;
    QLocalServer m_server;
    QLocalSocket *m_client = nullptr;
};

} // namespace

class QmpSessionTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void commandsAndEvents()
    {
        QTemporaryDir temp;
        FakeMonitor monitor(temp.filePath(u"qmp.sock"_s));
        QVERIFY(monitor.listen());
        QmpSession session(temp.filePath(u"qmp.sock"_s));
        QSignalSpy readySpy(&session, &QmpSession::ready);
        QSignalSpy eventSpy(&session, &QmpSession::eventReceived);
        session.start();
        QVERIFY(readySpy.wait(5000));
        QCOMPARE(session.qemuVersion(), QVersionNumber(10, 2, 0));

        QString name;
        session.execute(u"query-name"_s, {}, [&name](const Result<QJsonValue> &result) {
            name = result ? result->toObject().value("name"_L1).toString() : u"error"_s;
        });
        QTRY_COMPARE(name, u"fake"_s);

        QStringList refusal;
        session.execute(u"bad"_s, {}, [&refusal](const Result<QJsonValue> &result) {
            refusal = result ? QStringList{u"accepted"_s} : result.error().details;
        });
        QTRY_COMPARE(refusal, QStringList{u"CommandNotFound"_s});

        monitor.write(R"({"event": "RESET", "data": {"guest": true}})");
        QTRY_COMPARE(eventSpy.size(), 1);
        QCOMPARE(eventSpy.at(0).at(0).toString(), u"RESET"_s);
    }

    void timeoutReportsOnce()
    {
        QTemporaryDir temp;
        FakeMonitor monitor(temp.filePath(u"qmp.sock"_s));
        QVERIFY(monitor.listen());
        QmpSession session(temp.filePath(u"qmp.sock"_s));
        session.start();
        QTRY_VERIFY(session.isReady());
        QList<ErrorCode> codes;
        session.execute(
            u"silent"_s,
            {},
            [&codes](const Result<QJsonValue> &result) {
                codes.append(result ? ErrorCode::Usage : result.error().code);
            },
            100);
        QTRY_COMPARE(codes.size(), 1);
        QVERIFY(codes.at(0) == ErrorCode::Timeout);
        session.stop();
        QCOMPARE(codes.size(), 1);
    }

    // QMP-4: the loss is reported, waiting commands fail, and the session comes back.
    void reconnects()
    {
        QTemporaryDir temp;
        FakeMonitor monitor(temp.filePath(u"qmp.sock"_s));
        QmpSession session(temp.filePath(u"qmp.sock"_s));
        session.setReconnectInterval(50);
        QSignalSpy readySpy(&session, &QmpSession::ready);
        QSignalSpy lostSpy(&session, &QmpSession::disconnected);
        // Nothing listens yet.
        session.start();
        QTest::qWait(120);
        QVERIFY(!session.isReady());

        QVERIFY(monitor.listen());
        QTRY_COMPARE(readySpy.size(), 1);

        bool failed = false;
        session.execute(u"silent"_s, {}, [&failed](const Result<QJsonValue> &result) {
            failed = !result && result.error().code == ErrorCode::Io;
        });
        monitor.close();
        QTRY_COMPARE(lostSpy.size(), 1);
        QVERIFY(failed);
        QVERIFY(!session.isReady());

        QVERIFY(monitor.listen());
        QTRY_COMPARE(readySpy.size(), 2);
    }

    void commandWithoutConnectionFails()
    {
        QmpSession session(u"/nonexistent/qmp.sock"_s);
        bool failed = false;
        session.execute(u"query-name"_s, {}, [&failed](const Result<QJsonValue> &result) {
            failed = !result && result.error().code == ErrorCode::WrongState;
        });
        QVERIFY(failed);
    }

    void sessionDeletedInACallback()
    {
        QTemporaryDir temp;
        FakeMonitor monitor(temp.filePath(u"qmp.sock"_s));
        QVERIFY(monitor.listen());
        auto *session = new QmpSession(temp.filePath(u"qmp.sock"_s));
        session->start();
        QTRY_VERIFY(session->isReady());
        bool called = false;
        session->execute(u"query-name"_s, {}, [&called, session](const Result<QJsonValue> &) {
            called = true;
            delete session;
        });
        QTRY_VERIFY(called);
        QTest::qWait(50);
    }

    void garbageEndsTheConnection()
    {
        QTemporaryDir temp;
        FakeMonitor monitor(temp.filePath(u"qmp.sock"_s));
        QVERIFY(monitor.listen());
        QmpSession session(temp.filePath(u"qmp.sock"_s));
        QSignalSpy lostSpy(&session, &QmpSession::disconnected);
        session.start();
        QTRY_VERIFY(session.isReady());
        monitor.write("this is not QMP");
        QTRY_COMPARE(lostSpy.size(), 1);
    }
};

QTEST_GUILESS_MAIN(QmpSessionTest)

#include "qmpsessiontest.moc"
