// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "display/agentprotocol.h"
#include "display/filetransfer.h"
#include "display/guestagent.h"
#include "fakeagent.h"
#include "lifecycle/guestcommand.h"
#include "manage/templates.h"
#include "qmp/qemuguestagent.h"

#include <QBuffer>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QSemaphore>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QtEndian>

#include <algorithm>
#include <functional>
#include <memory>

using namespace PlasmaVm;
using namespace PlasmaVm::FakeAgent;
using namespace Qt::StringLiterals;

namespace
{

/// Runs a QEMU guest agent that answers with @p answer in a thread of its own.
class AnsweringAgent
{
public:
    AnsweringAgent(const QString &path, std::function<QByteArray(const QByteArray &)> answer)
    {
        QSemaphore listening;
        m_thread.reset(QThread::create([path, answer = std::move(answer), &listening] {
            QLocalServer server;
            server.listen(path);
            listening.release();
            if (!server.waitForNewConnection(5000)) {
                return;
            }
            const std::unique_ptr<QLocalSocket> socket(server.nextPendingConnection());
            while (socket->canReadLine() || socket->waitForReadyRead(3000)) {
                while (socket->canReadLine()) {
                    socket->write(answer(socket->readLine()));
                    socket->flush();
                }
            }
        }));
        m_thread->start();
        listening.acquire();
    }
    ~AnsweringAgent()
    {
        m_thread->wait();
    }

private:
    std::unique_ptr<QThread> m_thread;
};

} // namespace

class AgentTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    // AGT-4: a message is the same however it is cut.
    void messagesInParts()
    {
        const QByteArray text(5000, 'x');
        const QByteArray stream =
            AgentProtocol::encode(Type::Clipboard, text) + AgentProtocol::encode(Type::ClipboardRelease) + AgentProtocol::encode(Type::Reply, "12345678");
        const QList<Message> expected{{4, text}, {9, {}}, {3, "12345678"}};
        QCOMPARE(readAll(stream), expected);
        for (const qsizetype step : {1, 7, 2055, 2056}) {
            Reader reader;
            QList<Message> messages;
            for (qsizetype i = 0; i < stream.size(); i += step) {
                reader.feed(stream.mid(i, step));
                while (const std::optional<Message> next = reader.next()) {
                    messages.append(*next);
                }
            }
            QCOMPARE(messages, expected);
        }
    }

    void bothPortsMix()
    {
        // The second port in the middle of a message of the first one.
        const QByteArray first = AgentProtocol::encode(Type::Reply, "abcdefgh").sliced(8);
        QByteArray second = AgentProtocol::encode(Type::ClipboardRelease);
        second.replace(0, 4, word(2));
        const QByteArray stream = word(1) + word(10) + first.first(10) + second + word(1) + word(static_cast<quint32>(first.size() - 10)) + first.sliced(10);
        QCOMPARE(readAll(stream), (QList<Message>{{9, {}}, {3, "abcdefgh"}}));
    }

    void nonsenseIsRefused_data()
    {
        QTest::addColumn<QByteArray>("data");
        const QByteArray header = word(1) + word(4) + word(0) + word(0);
        QTest::newRow("port 0") << word(0) + word(4) + word(0);
        QTest::newRow("port 3") << word(3) + word(4) + word(0);
        QTest::newRow("large chunk") << word(1) + word(AgentProtocol::MaxChunk + 1);
        QTest::newRow("protocol") << word(1) + word(20) + word(2) + word(4) + word(0) + word(0) + word(0);
        QTest::newRow("size") << word(1) + word(20) + header + word(0xffffffff);
        QTest::newRow("text") << QByteArray("GET / HTTP/1.1\r\n");
    }
    void nonsenseIsRefused()
    {
        QFETCH(QByteArray, data);
        Reader reader;
        reader.feed(QByteArray(AgentProtocol::encode(Type::ClipboardRelease) + data));
        QVERIFY(reader.failed() && !reader.next());
        reader.feed(AgentProtocol::encode(Type::ClipboardRelease));
        QVERIFY(reader.failed() && !reader.next());
    }

    // CLP-6: something that is only too large does not stop the rest.
    void tooLargeIsSkipped()
    {
        const QList<Message> messages =
            readAll(AgentProtocol::encode(Type::Clipboard, QByteArray(AgentProtocol::MaxData + 1, 'x')) + AgentProtocol::encode(Type::ClipboardRelease));
        QCOMPARE(messages.size(), 2);
        QVERIFY(messages.at(0).skipped && messages.at(0).data.isEmpty());
        QVERIFY(!messages.at(1).skipped && messages.at(1).type == 9);
    }

    // CLP-2.
    void lineEndsAndUnicode()
    {
        const QString text = u"Grüße 👋\nzwei\r\ndrei"_s;
        QCOMPARE(*AgentProtocol::textForGuest(text, false), u"Grüße 👋\nzwei\ndrei"_s.toUtf8());
        QCOMPARE(*AgentProtocol::textForGuest(text, true), u"Grüße 👋\r\nzwei\r\ndrei"_s.toUtf8());
        QCOMPARE(*receivedText(word(1) + "a\r\nb\nc" + QByteArray(2, '\0')), u"a\nb\nc"_s);
        QCOMPARE(*receivedText(word(1)), QString());
        QVERIFY(!receivedText(word(1) + "\xc3\x28"));
        QVERIFY(!receivedText(word(1) + QByteArray("a\0b", 3)));
        QVERIFY(!receivedText(word(0)) && !receivedText("abc"));
        // Exactly the limit, also when the line ends or the letters make it larger.
        QVERIFY(AgentProtocol::textForGuest(QString(AgentProtocol::MaxText, u'x'), false).has_value());
        QVERIFY(!AgentProtocol::textForGuest(QString(AgentProtocol::MaxText + 1, u'x'), false));
        QVERIFY(!AgentProtocol::textForGuest(QString(AgentProtocol::MaxText, u'\n'), true));
        QVERIFY(!AgentProtocol::textForGuest(QString(AgentProtocol::MaxText, u'é'), false));
    }

    // The bytes that the agent of Debian 13 understood in the first trial.
    void monitorsMessage()
    {
        const QList<Message> one = readAll(AgentProtocol::monitors({QRect(0, 0, 1234, 777)}));
        QCOMPARE(one, (QList<Message>{{2, word(1) + word(0) + word(777) + word(1234) + word(32) + word(0) + word(0)}}));
        const QList<Message> two = readAll(AgentProtocol::monitors({QRect(), QRect(0, 0, 800, 600)}));
        QCOMPARE(two.at(0).data.first(28), word(2) + word(1) + QByteArray(20, '\0'));
    }

    void linuxGuest()
    {
        Guest guest;
        QSignalSpy ready(guest.agent.get(), &GuestAgent::readyChanged);
        QVERIFY(!guest.agent->isReady() && !guest.agent->hasClipboard());
        guest.start(Linux);
        QCOMPARE(ready.size(), 1);

        // Into the guest.
        QVERIFY(guest.agent->offer(u"one\ntwo"_s));
        QCOMPARE(*guest.receive(), (Message{7, QByteArray(4, '\0') + word(1)}));
        guest.send(AgentProtocol::request(true, AgentProtocol::Utf8Text));
        QCOMPARE(*guest.receive(), (Message{4, QByteArray(4, '\0') + word(1) + "one\ntwo"}));
        // CLP-3: after that there is nothing to get any more.
        guest.agent->withdraw();
        QCOMPARE(*guest.receive(), (Message{9, QByteArray(4, '\0')}));
        guest.send(AgentProtocol::request(true, AgentProtocol::Utf8Text));
        QCOMPARE(*guest.receive(), (Message{4, QByteArray(4, '\0') + word(0)}));
        // CLP-6.
        QVERIFY(!guest.agent->offer(QString(AgentProtocol::MaxText + 1, u'x')));

        // Out of the guest.
        QSignalSpy offered(guest.agent.get(), &GuestAgent::offered);
        QSignalSpy received(guest.agent.get(), &GuestAgent::textReceived);
        QSignalSpy failed(guest.agent.get(), &GuestAgent::failed);
        // What nobody asked for is ignored.
        guest.send(AgentProtocol::clipboardData(true, AgentProtocol::Utf8Text, "surprise"));
        // The text that is marked on X11 is not the clipboard.
        guest.send(message(Type::ClipboardGrab, word(1) + word(1)));
        guest.send(AgentProtocol::grab(true, {AgentProtocol::Utf8Text}));
        QTRY_COMPARE(offered.size(), 1);
        QVERIFY(offered.at(0).at(0).toBool());
        guest.agent->requestText();
        QCOMPARE(*guest.receive(), (Message{8, QByteArray(4, '\0') + word(1)}));
        guest.send(AgentProtocol::clipboardData(true, AgentProtocol::Utf8Text, "from the guest"));
        QTRY_COMPARE(received.size(), 1);
        QCOMPARE(received.at(0).at(0).toString(), u"from the guest"_s);
        guest.agent->requestText();
        guest.send(AgentProtocol::clipboardData(true, AgentProtocol::Utf8Text, std::nullopt));
        QTRY_COMPARE(failed.size(), 1);
        guest.agent->requestText();
        guest.send(AgentProtocol::encode(Type::Clipboard, QByteArray(AgentProtocol::MaxData + 1, 'x')));
        QTRY_COMPARE(failed.size(), 2);
        QCOMPARE(received.size(), 1);
        // A picture.
        guest.send(message(Type::ClipboardGrab, QByteArray(4, '\0') + word(2)));
        QTRY_COMPARE(offered.size(), 2);
        QVERIFY(!offered.at(1).at(0).toBool());
    }

    // The agent for Windows has one clipboard and other line ends.
    void windowsGuest()
    {
        Guest guest;
        guest.start(Windows);
        QVERIFY(guest.agent->offer(u"one\ntwo"_s));
        QCOMPARE(*guest.receive(), (Message{7, word(1)}));
        guest.send(AgentProtocol::request(false, AgentProtocol::Utf8Text));
        QCOMPARE(*guest.receive(), (Message{4, word(1) + "one\r\ntwo"}));
        QSignalSpy received(guest.agent.get(), &GuestAgent::textReceived);
        guest.agent->requestText();
        guest.send(AgentProtocol::clipboardData(false, AgentProtocol::Utf8Text, "a\r\nb"));
        QTRY_COMPARE(received.size(), 1);
        QCOMPARE(received.at(0).at(0).toString(), u"a\nb"_s);
        guest.agent->setMonitor(0, QSize(1000, 700));
        QCOMPARE(guest.receive()->type, 8U);
        QCOMPARE(guest.receive()->type, 2U);
    }

    // The agent ends and starts again, in the middle of a message.
    void agentStartsAgain()
    {
        Guest guest;
        guest.start(Linux);
        guest.send(AgentProtocol::clipboardData(true, AgentProtocol::Utf8Text, QByteArray(3000, 'x')).first(2500));
        QTest::qWait(20);
        QSignalSpy ready(guest.agent.get(), &GuestAgent::readyChanged);
        // Another port says nothing about this one.
        Q_EMIT guest.session.eventReceived(u"VSERPORT_CHANGE"_s, {{u"id"_s, u"guest-agent-port"_s}, {u"open"_s, false}});
        QCOMPARE(ready.size(), 0);
        Q_EMIT guest.session.eventReceived(u"VSERPORT_CHANGE"_s, {{u"id"_s, u"spice-agent-port"_s}, {u"open"_s, false}});
        QCOMPARE(ready.size(), 1);
        QVERIFY(!guest.agent->isReady());
        guest.accept();
        guest.start(Linux);
        QCOMPARE(ready.size(), 2);

        // One that starts without that event asks for our capabilities.
        QVERIFY(guest.agent->offer(u"old"_s));
        (void)guest.receive();
        guest.send(announcement(Linux, true));
        QTRY_COMPARE(ready.size(), 4);
        const std::optional<Message> answer = guest.receive();
        QVERIFY(answer && answer->type == 6 && answer->data.startsWith(word(0)));
        (void)guest.receive();
        guest.send(AgentProtocol::request(true, AgentProtocol::Utf8Text));
        QCOMPARE(*guest.receive(), (Message{4, QByteArray(4, '\0') + word(0)}));
    }

    // AGT-4: no connection again until the agent itself starts again.
    void nonsenseClosesTheChannel()
    {
        Guest guest;
        guest.start(Linux);
        guest.send("this is no message of an agent");
        QTRY_VERIFY(!guest.agent->isReady());
        QTRY_COMPARE(guest.socket->state(), QLocalSocket::UnconnectedState);
        QTest::qWait(1200);
        QVERIFY(!guest.server.hasPendingConnections());
        Q_EMIT guest.session.eventReceived(u"VSERPORT_CHANGE"_s, {{u"id"_s, u"spice-agent-port"_s}, {u"open"_s, false}});
        guest.accept();
        guest.start(Linux);
    }

    // CLP-7: a guest that asks without end and never reads costs a limited amount of memory.
    void guestThatDoesNotRead()
    {
        Guest guest;
        guest.start(Linux);
        guest.socket->setReadBufferSize(1);
        int asked = 0;
        QVERIFY(guest.agent->offer({}, [&asked] {
            ++asked;
            return QByteArray(AgentProtocol::MaxPicture, 'x');
        }));
        for (int i = 0; i < 8; ++i) {
            guest.send(AgentProtocol::request(true, AgentProtocol::PngPicture));
        }
        // The picture is made once, and there is no second one while the first waits.
        QSignalSpy offered(guest.agent.get(), &GuestAgent::offered);
        guest.send(AgentProtocol::grab(true, {3}));
        QTRY_COMPARE(offered.size(), 1);
        QCOMPARE(asked, 1);
        QVERIFY(guest.agent->isReady());
        QVERIFY(guest.agent->waiting() > AgentProtocol::MaxPicture - (1 << 20) && guest.agent->waiting() < AgentProtocol::MaxPicture + (1 << 20));
    }

    void guestThatAsksWithoutEnd()
    {
        Guest guest;
        guest.start(Linux);
        int asked = 0;
        QVERIFY(guest.agent->offer({}, [&asked] {
            ++asked;
            return QByteArray();
        }));
        QVERIFY(guest.receive().has_value());
        // Each round of the event loop does a part of it, also of what came at once.
        constexpr int Count = 500;
        QByteArray many;
        for (int i = 0; i < Count; ++i) {
            many += AgentProtocol::request(true, AgentProtocol::PngPicture);
        }
        guest.send(many);
        for (int i = 0; i < Count; ++i) {
            QCOMPARE(guest.receive().value_or(Message{}).type, 4U);
        }
        QCOMPARE(asked, 1);
        // An agent that starts again and again is not one.
        for (int i = 0; i < 20; ++i) {
            guest.send(announcement(Linux, true));
        }
        QTRY_VERIFY(!guest.agent->isReady());
    }

    // The answer to the last question counts, also when an earlier one comes late.
    void answersInOrder()
    {
        Guest guest;
        guest.start(Linux);
        QSignalSpy texts(guest.agent.get(), &GuestAgent::textReceived);
        guest.agent->requestText();
        guest.agent->requestText();
        guest.send(AgentProtocol::clipboardData(true, AgentProtocol::Utf8Text, "old"));
        guest.send(AgentProtocol::clipboardData(true, AgentProtocol::Utf8Text, "new"));
        QTRY_COMPARE(texts.size(), 1);
        QCOMPARE(texts.at(0).at(0).toString(), u"new"_s);
    }

    // USE-6.
    void pictureHeaders()
    {
        const auto png = [](quint32 width, quint32 height) {
            QByteArray data = QByteArray::fromHex("89504e470d0a1a0a0000000d49484452");
            for (const quint32 value : {width, height}) {
                QByteArray number = word(value);
                std::ranges::reverse(number);
                data += number;
            }
            return data;
        };
        QVERIFY(AgentProtocol::isPicture(png(1, 1)) && AgentProtocol::isPicture(png(7680, 4320)));
        QVERIFY(!AgentProtocol::isPicture(png(0, 5)) && !AgentProtocol::isPicture(png(5, 0)));
        QVERIFY(!AgentProtocol::isPicture(png(100'000, 100'000)) && !AgentProtocol::isPicture(png(0xffffffff, 0xffffffff)));
        QVERIFY(!AgentProtocol::isPicture(png(1, 1).chopped(1)) && !AgentProtocol::isPicture({})
                && !AgentProtocol::isPicture("GIF89a and something else that is long"));
        QImage image(20, 10, QImage::Format_RGB32);
        image.fill(Qt::red);
        QByteArray real;
        QBuffer buffer(&real);
        QVERIFY(buffer.open(QIODevice::WriteOnly) && image.save(&buffer, "PNG"));
        QVERIFY(AgentProtocol::isPicture(real));
        QCOMPARE(AgentProtocol::receivedPicture(QByteArray(word(2) + real)), std::optional(real));
        QVERIFY(!AgentProtocol::receivedPicture(QByteArray(word(1) + real)) && !AgentProtocol::receivedPicture(QByteArray("ab")));
    }

    void pictures()
    {
        Guest guest;
        guest.start(Linux);
        const QByteArray selection(4, '\0');
        int asked = 0;
        QVERIFY(guest.agent->offer(u"text"_s, [&asked] {
            ++asked;
            return QByteArray("picture");
        }));
        QCOMPARE(*guest.receive(), (Message{7, selection + word(1) + word(2)}));
        guest.send(AgentProtocol::request(true, AgentProtocol::Utf8Text));
        QCOMPARE(*guest.receive(), (Message{4, selection + word(1) + "text"}));
        // Only a program that wants it costs something.
        QCOMPARE(asked, 0);
        guest.send(AgentProtocol::request(true, AgentProtocol::PngPicture));
        QCOMPARE(*guest.receive(), (Message{4, selection + word(2) + "picture"}));
        QCOMPARE(asked, 1);
        // Another kind, and one that is not there any more.
        guest.send(AgentProtocol::request(true, 3));
        QCOMPARE(*guest.receive(), (Message{4, selection + word(0)}));
        QVERIFY(guest.agent->offer({}, [] {
            return QByteArray();
        }));
        QCOMPARE(*guest.receive(), (Message{7, selection + word(2)}));
        guest.send(AgentProtocol::request(true, AgentProtocol::PngPicture));
        QCOMPARE(*guest.receive(), (Message{4, selection + word(0)}));
        // A text that is too large does not take the picture along.
        QVERIFY(!guest.agent->offer(QString(AgentProtocol::MaxText + 1, u'x'), [] {
            return QByteArray("picture");
        }));
        QCOMPARE(*guest.receive(), (Message{7, selection + word(2)}));

        QSignalSpy offered(guest.agent.get(), &GuestAgent::offered);
        QSignalSpy pictures(guest.agent.get(), &GuestAgent::pictureReceived);
        QSignalSpy failed(guest.agent.get(), &GuestAgent::failed);
        guest.send(AgentProtocol::grab(true, {3, AgentProtocol::PngPicture}));
        QTRY_COMPARE(offered.size(), 1);
        QCOMPARE(offered.at(0), (QVariantList{false, true}));
        const QByteArray png = QByteArray::fromHex("89504e470d0a1a0a0000000d494844520000000200000003") + QByteArray(5000, 'x');
        guest.agent->requestPicture();
        QCOMPARE(guest.receive()->type, 8U);
        guest.send(AgentProtocol::clipboardData(true, AgentProtocol::PngPicture, png));
        QTRY_COMPARE(pictures.size(), 1);
        QCOMPARE(pictures.at(0).at(0).toByteArray(), png);
        // Something else than what was asked for.
        guest.agent->requestPicture();
        guest.send(AgentProtocol::clipboardData(true, AgentProtocol::Utf8Text, "text"));
        QTRY_COMPARE(failed.size(), 1);
        guest.agent->requestPicture();
        guest.send(AgentProtocol::clipboardData(true, AgentProtocol::PngPicture, "no picture"));
        QTRY_COMPARE(failed.size(), 2);
        QCOMPARE(pictures.size(), 1);
    }

    // USE-7.
    void fileNames()
    {
        const auto name = [](const QString &text, bool windows = false) {
            return AgentProtocol::fileNameForGuest(text, windows);
        };
        QCOMPARE(name(u"Grüße 1.txt"_s), u"Grüße 1.txt"_s);
        QCOMPARE(name(u"a\nsize=5"_s), u"a_size=5"_s);
        QCOMPARE(name(u"../a\\b"_s), u".._a_b"_s);
        QCOMPARE(name(u" a "_s), u"_a_"_s);
        QCOMPARE(name(u"what?.txt"_s), u"what?.txt"_s);
        QCOMPARE(name(u"what?.txt."_s, true), u"what_.txt_"_s);
        QCOMPARE(name({}), u"_"_s);
        QCOMPARE(name(u".."_s), u"_"_s);
        QCOMPARE(AgentProtocol::parseFileStatus(QByteArray(word(5) + word(3))),
                 std::optional(AgentProtocol::FileStatus{5, AgentProtocol::FileResult::Success}));
        QCOMPARE(AgentProtocol::parseFileStatus(QByteArray(word(5) + word(99) + "more")),
                 std::optional(AgentProtocol::FileStatus{5, AgentProtocol::FileResult::Error}));
        QVERIFY(!AgentProtocol::parseFileStatus(word(5)));
    }

    void files()
    {
        const QTemporaryDir folder;
        QStringList paths;
        const QByteArray large = QByteArray("0123456789abcdef").repeated(20'000);
        for (const auto &[name, content] :
             {std::pair(u"large.bin"_s, large), std::pair(u"empty"_s, QByteArray()), std::pair(u"small.txt"_s, QByteArray("small"))}) {
            paths.append(folder.filePath(name));
            QFile file(paths.constLast());
            QVERIFY(file.open(QIODevice::WriteOnly) && file.write(content) == content.size());
        }
        const Result<qint64> total = FileTransfer::check(paths);
        QVERIFY(total.has_value());
        QCOMPARE(*total, large.size() + 5);
        QVERIFY(!FileTransfer::check({folder.path()}) && !FileTransfer::check({paths.at(0), u"/nonexistent"_s}) && !FileTransfer::check({u"/dev/null"_s}));

        Guest guest;
        guest.start(Linux);
        QVERIFY(guest.agent->hasFiles());
        const auto answer = [&guest](quint32 id, AgentProtocol::FileResult result) {
            guest.send(message(Type::FileStatus, word(id) + word(static_cast<quint32>(result))));
        };
        /// All data of one file, until it has @p size.
        const auto content = [&guest](quint32 id, qsizetype size) {
            QByteArray all;
            do {
                const std::optional<Message> part = guest.receive();
                if (!part || part->type != 12 || !part->data.startsWith(word(id))
                    || part->data.mid(4, 8) != word(static_cast<quint32>(part->data.size() - 12)) + word(0)) {
                    return QByteArray("wrong");
                }
                all += part->data.sliced(12);
            } while (all.size() < size);
            return all;
        };
        const auto start = [](quint32 id, const QByteArray &name, qsizetype size) {
            return Message{10, word(id) + "[vdagent-file-xfer]\nname=" + name + "\nsize=" + QByteArray::number(size) + '\n' + QByteArray(1, '\0')};
        };
        {
            FileTransfer transfer(guest.agent, paths, *total);
            QSignalSpy finished(&transfer, &FileTransfer::finished);
            QSignalSpy progressed(&transfer, &FileTransfer::progressed);
            transfer.start();
            QCOMPARE(*guest.receive(), start(1, "large.bin", large.size()));
            // Nothing is sent before the guest says so, and another file is not this one.
            answer(7, AgentProtocol::FileResult::Error);
            QVERIFY(guest.isSilent());
            answer(1, AgentProtocol::FileResult::CanSendData);
            QVERIFY(content(1, large.size()) == large);
            QVERIFY(guest.isSilent());
            answer(1, AgentProtocol::FileResult::Success);
            QCOMPARE(*guest.receive(), start(2, "empty", 0));
            answer(2, AgentProtocol::FileResult::CanSendData);
            QCOMPARE(content(2, 0), QByteArray());
            answer(2, AgentProtocol::FileResult::Success);
            QCOMPARE(*guest.receive(), start(3, "small.txt", 5));
            answer(3, AgentProtocol::FileResult::CanSendData);
            QCOMPARE(content(3, 5), "small");
            QCOMPARE(finished.size(), 0);
            answer(3, AgentProtocol::FileResult::Success);
            QTRY_COMPARE(finished.size(), 1);
            QVERIFY(finished.at(0).at(0).value<Status>().has_value());
            QCOMPARE(progressed.constLast().at(0).toInt(), 99);
        }
        const auto codeOf = [](const QSignalSpy &finished) {
            const auto status = finished.at(0).at(0).value<Status>();
            return status ? ErrorCode::Failure : status.error().code;
        };
        {
            // Stopped by the user in the middle. The guest hears it.
            FileTransfer transfer(guest.agent, {paths.at(0)}, large.size());
            QSignalSpy finished(&transfer, &FileTransfer::finished);
            transfer.start();
            QCOMPARE(guest.receive()->type, 10U);
            transfer.cancel();
            QCOMPARE(*guest.receive(), (Message{11, word(4) + word(1)}));
            QCOMPARE(finished.size(), 1);
            QVERIFY(codeOf(finished) == ErrorCode::Cancelled);
            answer(4, AgentProtocol::FileResult::CanSendData);
            QVERIFY(guest.isSilent());
        }
        {
            // The guest says no, or says that it has everything before it has.
            for (const AgentProtocol::FileResult result : {AgentProtocol::FileResult::NotEnoughSpace, AgentProtocol::FileResult::Success}) {
                FileTransfer transfer(guest.agent, paths, *total);
                QSignalSpy finished(&transfer, &FileTransfer::finished);
                transfer.start();
                const std::optional<Message> begin = guest.receive();
                QCOMPARE(begin->type, 10U);
                guest.send(message(Type::FileStatus, begin->data.first(4) + word(static_cast<quint32>(result))));
                QTRY_COMPARE(finished.size(), 1);
                QVERIFY(!finished.at(0).at(0).value<Status>());
                QVERIFY(guest.isSilent());
            }
        }
        {
            // It says nothing.
            FileTransfer transfer(guest.agent, {paths.at(2)}, 5);
            transfer.setPatience(50);
            QSignalSpy finished(&transfer, &FileTransfer::finished);
            transfer.start();
            QTRY_COMPARE(finished.size(), 1);
            QVERIFY(codeOf(finished) == ErrorCode::Timeout);
            QCOMPARE(guest.receive()->type, 10U);
            QCOMPARE(guest.receive()->type, 11U);
        }
        {
            // The window is closed: the guest does not wait for the rest.
            auto transfer = std::make_unique<FileTransfer>(guest.agent, QStringList{paths.at(2)}, 5);
            transfer->start();
            QCOMPARE(guest.receive()->type, 10U);
            transfer.reset();
            QCOMPARE(guest.receive()->type, 11U);
        }
        {
            FileTransfer transfer(guest.agent, {paths.at(2)}, 5);
            QSignalSpy finished(&transfer, &FileTransfer::finished);
            transfer.start();
            QCOMPARE(guest.receive()->type, 10U);
            guest.socket->disconnectFromServer();
            QTRY_COMPARE(finished.size(), 1);
            QVERIFY(codeOf(finished) == ErrorCode::Failure);
        }
    }

    void guestWithoutFiles()
    {
        Guest guest;
        guest.start(Linux | bit(Capability::FilesDisabled));
        QVERIFY(guest.agent->isReady() && !guest.agent->hasFiles());
    }

    // TPL-6.
    void sysprep()
    {
        QStringList asked;
        QStringList arguments;
        int answers = 0;
        // What the guest does after sysprep ended.
        QJsonObject end{{u"exited"_s, true}, {u"exitcode"_s, 0}};
        bool turnsOff = true;
        bool off = false;
        QString system = u"mswindows"_s;
        // What Windows says about the encryption of its disk, one answer after another.
        QStringList bitLocker{u"ready"_s};
        QString refuses;
        ErrorCode refusal = ErrorCode::Failure;
        const Templates::AgentCall ask = [&](const QString &command, const QJsonObject &with) -> Result<QJsonValue> {
            asked.append(command);
            if (command == u"guest-exec"_s && with.value("path"_L1).toString() == "powershell.exe"_L1) {
                return QJsonObject{{u"pid"_s, 55}};
            }
            if (command == u"guest-exec-status"_s && with.value("pid"_L1).toInt() == 55) {
                const QString state = bitLocker.size() > 1 ? bitLocker.takeFirst() : bitLocker.constFirst();
                return QJsonObject{{u"exited"_s, true}, {u"out-data"_s, QString::fromLatin1((state + u"\r\n"_s).toUtf8().toBase64())}};
            }
            if (command == refuses) {
                return fail(refusal, u"no"_s);
            }
            if (command == u"guest-get-osinfo"_s) {
                return QJsonObject{{u"id"_s, system}};
            }
            if (command == u"guest-exec"_s) {
                const QJsonArray list = with.value("arg"_L1).toArray();
                for (const QJsonValue &argument : list) {
                    arguments.append(argument.toString());
                }
                return QJsonObject{{u"pid"_s, 77}};
            }
            if (with.value("pid"_L1).toInt() != 77) {
                return fail(ErrorCode::Failure, u"unknown process"_s);
            }
            if (++answers < 3) {
                return QJsonObject{{u"exited"_s, false}};
            }
            off = turnsOff;
            return end;
        };
        const auto isOff = [&off] {
            return off;
        };
        const Templates::SysprepTimes times{1, 20};
        const auto prepare = [&](const TaskControl &control = {}) {
            asked.clear();
            answers = 0;
            off = false;
            return Templates::runSysprep(ask, isOff, control, times);
        };
        QVERIFY(prepare().has_value());
        QCOMPARE(arguments, (QStringList{u"/generalize"_s, u"/oobe"_s, u"/shutdown"_s, u"/quiet"_s}));
        QCOMPARE(answers, 3);

        // Encrypted by Windows itself: it is decrypted first. A Windows without BitLocker says nothing.
        for (const QStringList &states : {QStringList{u"decrypting"_s, u"decrypting"_s, u"ready"_s}, QStringList{QString()}}) {
            bitLocker = states;
            arguments.clear();
            QVERIFY(prepare().has_value());
            QCOMPARE(bitLocker.size(), 1);
            QCOMPARE(arguments.size(), 4);
        }
        // Encrypted by somebody: nothing is touched.
        bitLocker = {u"protected"_s};
        arguments.clear();
        const Status guarded = prepare();
        QVERIFY(!guarded && guarded.error().message.contains(u"BitLocker"_s) && arguments.isEmpty());
        bitLocker = {u"decrypting"_s};
        const Status slow = Templates::runSysprep(ask, isOff, {}, {1, 20, 30});
        QVERIFY(!slow && slow.error().code == ErrorCode::Timeout && arguments.isEmpty());
        bitLocker = {u"ready"_s};

        turnsOff = false;
        const Status stays = prepare();
        QVERIFY(!stays && stays.error().message.contains(u"setupact.log"_s));
        end.insert(u"exitcode"_s, 5);
        const Status failed = prepare();
        QVERIFY(!failed && failed.error().fullText().contains(u'5'));

        // An agent that answers but does not know sysprep: the guest started again.
        refuses = u"guest-exec-status"_s;
        const Status forgot = prepare();
        QVERIFY(!forgot && forgot.error().fullText().contains(u"started again"_s));

        // A guest on its way down does not answer any more.
        refusal = ErrorCode::Io;
        const Status late = Templates::runSysprep(ask, isOff, {}, {1, 20, 30});
        QVERIFY(!late && late.error().fullText().contains(u"in time"_s));
        int looks = 0;
        QVERIFY(Templates::runSysprep(
                    ask,
                    [&looks] {
                        return ++looks > 4;
                    },
                    {},
                    times)
                    .has_value());
        TaskControl cancelled;
        cancelled.cancelled = [] {
            return true;
        };
        const Status given = prepare(cancelled);
        QVERIFY(!given && given.error().code == ErrorCode::Cancelled);

        // Nothing is started in what is not Microsoft Windows, or without an answer.
        refuses.clear();
        system = u"debian"_s;
        QVERIFY(!prepare());
        QCOMPARE(asked, QStringList{u"guest-get-osinfo"_s});
        refuses = u"guest-get-osinfo"_s;
        QVERIFY(prepare().error().message.contains(u"/generalize"_s));
        system = u"mswindows"_s;
        refuses = u"guest-exec"_s;
        QVERIFY(!prepare());
    }

    // GCM-3: nothing of the guest changes the terminal.
    void readableOutput()
    {
        QCOMPARE(GuestCommand::readable("one\ttwo\r\nthree\n"), u"one\ttwo\nthree\n"_s);
        QCOMPARE(GuestCommand::readable("\x1b[31mred\x1b[0m \x1b[2J\x1b[1;1Hx"), u"red x"_s);
        QCOMPARE(GuestCommand::readable("\x1b]0;title\x07y\x1b]2;t\x1b\\z"), u"yz"_s);
        QCOMPARE(GuestCommand::readable("a\x1b[12\nb\x1b]no end\nc\x1b"), u"a\nb\nc"_s);
        QCOMPARE(GuestCommand::readable("bell\x07 back\x08 \xc2\x9b"
                                        "1m \xe2\x80\xae"
                                        "evil caf\xc3\xa9"),
                 u"bell back 1m evil caf\u00e9"_s);
        QVERIFY(!GuestCommand::readable(QByteArray("\xff\x00\x01z", 4)).contains(QChar(1)));
    }

    // GCM-1, GCM-2: what an agent answers to a command.
    void commandsInTheGuest()
    {
        const QTemporaryDir folder;
        const QString path = folder.filePath(u"ga"_s);
        struct Case {
            QByteArray start;
            QList<QByteArray> states;
        };
        const auto run = [&path](const Case &answers, QJsonObject *asked = nullptr) {
            QFile::remove(path);
            // A connection for each question.
            const std::unique_ptr<QThread> thread(QThread::create([&answers, &path, asked] {
                QLocalServer server;
                server.listen(path);
                qsizetype state = 0;
                for (qsizetype i = 0; i <= answers.states.size() && server.waitForNewConnection(3000); ++i) {
                    const std::unique_ptr<QLocalSocket> socket(server.nextPendingConnection());
                    while (socket->canReadLine() || socket->waitForReadyRead(3000)) {
                        const QByteArray line = socket->readLine();
                        const QJsonObject command = QJsonDocument::fromJson(line.startsWith('\xff') ? line.sliced(1) : line).object();
                        const QString name = command.value(u"execute"_s).toString();
                        if (name == u"guest-sync-delimited"_s) {
                            socket->write("\xff{\"return\": " + QByteArray::number(command.value(u"arguments"_s).toObject().value(u"id"_s).toInteger())
                                          + "}\n");
                        } else if (name == u"guest-exec"_s) {
                            if (asked != nullptr) {
                                *asked = command.value(u"arguments"_s).toObject();
                            }
                            socket->write(answers.start);
                        } else {
                            socket->write(answers.states.at(state++));
                        }
                        socket->flush();
                    }
                }
            }));
            thread->start();
            const bool listens = QTest::qWaitFor([&path] {
                return QFileInfo::exists(path);
            });
            Result<GuestCommand::Outcome> outcome =
                listens ? GuestCommand::runAt(path, u"/bin/ls"_s, {u"-l"_s, u"a b"_s}) : fail(ErrorCode::Failure, u"no server"_s);
            thread->wait();
            return outcome;
        };
        QJsonObject asked;
        const Result<GuestCommand::Outcome> good = run(
            {"{\"return\": {\"pid\": 7}}\n",
             {"{\"return\": {\"exited\": false}}\n", "{\"return\": {\"exited\": true, \"exitcode\": 3, \"out-data\": \"aGk=\", \"err-data\": \"bm8=\"}}\n"}},
            &asked);
        QVERIFY2(good.has_value(), qPrintable(good ? QString() : good.error().fullText()));
        QCOMPARE(*good, (GuestCommand::Outcome{.exitCode = 3, .output = "hi", .errors = "no"}));
        QCOMPARE(asked.value(u"arg"_s).toArray(), (QJsonArray{u"-l"_s, u"a b"_s}));
        const Result<GuestCommand::Outcome> refused =
            run({"{\"error\": {\"class\": \"CommandNotFound\", \"desc\": \"Command guest-exec has been disabled\"}}\n", {}});
        QVERIFY(!refused && refused.error().code == ErrorCode::WrongState && refused.error().fullText().contains(u"/etc/sysconfig/qemu-ga"_s));
        const Result<GuestCommand::Outcome> absent =
            run({"{\"error\": {\"class\": \"GenericError\", \"desc\": \"Failed to execute child process: No such file\"}}\n", {}});
        QVERIFY(!absent && absent.error().code == ErrorCode::Failure);
        QVERIFY(!run({"{\"return\": 5}\n", {}}).has_value());

        const auto large =
            GuestCommand::parseStatus(QJsonObject{{u"exited"_s, true},
                                                  {u"signal"_s, 9},
                                                  {u"out-data"_s, QString::fromLatin1(QByteArray(GuestCommand::MaxOutputBytes + 5, 'x').toBase64())}});
        QVERIFY(large.has_value() && large->has_value());
        QCOMPARE((*large)->output.size(), GuestCommand::MaxOutputBytes);
        QVERIFY((*large)->isCut && (*large)->signal == 9);
        QVERIFY(!GuestCommand::parseStatus(QJsonValue(5)).has_value());
    }

    // AGT-7, AGT-8.
    void qemuAgent()
    {
        const QTemporaryDir folder;
        const QString path = folder.filePath(u"ga"_s);
        QStringList commands;
        {
            const AnsweringAgent agent(path, [&commands](const QByteArray &line) -> QByteArray {
                // The delimiter is no JSON.
                const QJsonObject command = QJsonDocument::fromJson(line.startsWith('\xff') ? line.sliced(1) : line).object();
                const QString name = command.value(u"execute"_s).toString();
                commands.append(name);
                if (name == u"guest-sync-delimited"_s) {
                    // An old answer first.
                    return "{\"return\": 5}\n\xff{\"return\": 6}\n\xff{\"return\": "
                        + QByteArray::number(command.value(u"arguments"_s).toObject().value(u"id"_s).toInteger()) + "}\n";
                }
                if (name == u"guest-get-host-name"_s) {
                    return "{\"return\": {\"host-name\": \"debian\\u0007-test\"}}\n";
                }
                if (name == u"guest-get-osinfo"_s) {
                    return "{\"error\": {\"class\": \"GenericError\", \"desc\": \"no\"}}\n";
                }
                if (name == u"guest-network-get-interfaces"_s) {
                    return "{\"return\": [{\"ip-addresses\": [{\"ip-address\": \"127.0.0.1\"}, {\"ip-address\": \"::1\"}]},"
                           "{\"ip-addresses\": [{\"ip-address\": \"192.0.2.7\"}, {\"ip-address\": \"fe80::1\"}, {\"ip-address\": \"2001:db8::7\"},"
                           "{\"ip-address\": \"<b>no</b>\"}]}, {}, 5]}\n";
                }
                return {};
            });
            Result<QemuGuestAgent> client = QemuGuestAgent::connectTo(path);
            QVERIFY2(client.has_value(), qPrintable(client ? QString() : client.error().fullText()));
            const GuestFacts facts = client->facts();
            QCOMPARE(facts.hostName, u"debian-test"_s);
            QVERIFY(facts.system.isEmpty());
            QCOMPARE(facts.addresses, (QStringList{u"192.0.2.7"_s, u"2001:db8::7"_s}));
            QVERIFY(client->shutDown().has_value());
        }
        QCOMPARE(commands.last(), u"guest-shutdown"_s);
    }

    void systemNames()
    {
        const auto name = [](const char *json) {
            return QemuGuestAgent::parseSystem(QJsonDocument::fromJson(json).object());
        };
        QCOMPARE(name(R"x({"name": "Debian GNU/Linux", "pretty-name": "Debian GNU/Linux 13 (trixie)"})x"), u"Debian GNU/Linux 13 (trixie)"_s);
        QCOMPARE(name(R"({"name": "Something"})"), u"Something"_s);
        QCOMPARE(name(R"({"pretty-name": "Windows 10 Pro", "version-id": "11"})"), u"Windows 11 Pro"_s);
        QCOMPARE(name(R"({"pretty-name": "Windows 10 Pro", "version-id": "10"})"), u"Windows 10 Pro"_s);
        QCOMPARE(name("{}"), QString());
    }

    void silentQemuAgent()
    {
        const QTemporaryDir folder;
        const QString path = folder.filePath(u"ga"_s);
        const AnsweringAgent agent(path, [](const QByteArray &) {
            return QByteArray();
        });
        const Result<QemuGuestAgent> client = QemuGuestAgent::connectTo(path, 300);
        QVERIFY(!client && client.error().code == ErrorCode::Timeout);
    }
};

QTEST_GUILESS_MAIN(AgentTest)

#include "agenttest.moc"
