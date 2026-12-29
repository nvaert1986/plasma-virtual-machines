// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Guest boot tests of the ways out of a VM: another viewer over SPICE, shared memory and a smartcard reader
// (SPC-1 to SPC-3, SHM-1, CRD-1). The viewer runs on a KWin of its own, and no card reader of this computer is
// used (TST-48).

#include "itestsupport.h"
#include "privatedesktop.h"

#include "display/displayclient.h"
#include "qemu/commandline.h"
#include "qmp/qmpclient.h"
#include "qmp/qmpsession.h"
#include "util/paths.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTest>

#include <linux/input-event-codes.h>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::ITest;

class LinksITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();
    QString m_error;

    Result<SerialSession> boot(const QString &name)
    {
        const Outcome started = env.tool({u"start"_s, name});
        if (started.exitCode != 0) {
            return fail(ErrorCode::Failure, u"start failed"_s, {started.err});
        }
        if (!env.waitForLog(name, QRegularExpression(u"login: "_s), env.bootTimeoutMs())) {
            return fail(ErrorCode::Timeout, u"no login prompt"_s);
        }
        return SerialSession::open(name);
    }

    bool set(const QString &name, const QString &key, const QString &value)
    {
        const Outcome outcome = env.tool({u"set"_s, name, key, value});
        m_error = outcome.err;
        return outcome.exitCode == 0;
    }

    [[nodiscard]] qint64 pidOf(const QString &name) const
    {
        QFile file(CommandLine::pidFile(env.runtimeDir(name)));
        return file.open(QIODevice::ReadOnly) ? file.readAll().trimmed().toLongLong() : 0;
    }

    /// The TCP and UDP sockets that a program has open.
    static QStringList networkSockets(qint64 pid)
    {
        QSet<QString> own;
        const QFileInfoList files = QDir(u"/proc/%1/fd"_s.arg(pid)).entryInfoList(QDir::Files | QDir::System | QDir::NoDotAndDotDot);
        for (const QFileInfo &entry : files) {
            static const QRegularExpression socket(u"socket:\\[(\\d+)\\]"_s);
            if (const auto match = socket.match(entry.readSymLink()); match.hasMatch()) {
                own.insert(match.captured(1));
            }
        }
        QStringList found;
        for (const char *kind : {"tcp", "tcp6", "udp", "udp6"}) {
            QFile list(u"/proc/%1/net/%2"_s.arg(pid).arg(QLatin1StringView(kind)));
            if (!list.open(QIODevice::ReadOnly)) {
                found.append(u"cannot read "_s + list.fileName());
                continue;
            }
            const QList<QByteArray> lines = list.readAll().split('\n');
            for (const QByteArray &line : lines) {
                const QStringList words = QString::fromLatin1(line).simplified().split(u' ');
                if (words.size() > 9 && own.contains(words.at(9))) {
                    found.append(QLatin1StringView(kind) + u' ' + words.at(1));
                }
            }
        }
        return found;
    }

    qsizetype spiceChannels(const QString &name)
    {
        Result<QmpClient> client = QmpClient::connectTo(CommandLine::controlMonitorSocket(env.runtimeDir(name)), 3000);
        const Result<QJsonValue> answer = client ? client->execute(u"query-spice"_s) : fail(client.error());
        m_error = answer ? QString::fromUtf8(QJsonDocument(answer->toObject()).toJson()) : answer.error().fullText();
        return answer ? answer->toObject().value("channels"_L1).toArray().size() : 0;
    }

private Q_SLOTS:
    void initTestCase()
    {
        ITEST_REQUIRE_ENVIRONMENT();
    }

    void cleanup()
    {
        env.stopAll();
    }

    void cleanupTestCase()
    {
        env.destroyAll();
    }

    // SPC-1 to SPC-3: the built-in screen and another viewer at the same time, without a port.
    void otherViewer()
    {
        const QString name = u"viewed"_s;
        const Status created = env.createVm(name, {u"--video"_s, u"vga"_s});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        QVERIFY(env.tool({u"viewer"_s, name}).exitCode != 0);
        QVERIFY2(set(name, u"spice"_s, u"on"_s), qPrintable(m_error));
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        const QString socket = CommandLine::spiceScreenSocket(env.runtimeDir(name));
        QVERIFY(QFileInfo::exists(socket));
        QCOMPARE(QFile::permissions(env.runtimeDir(name)) & (QFile::ReadGroup | QFile::ExeGroup | QFile::ReadOther | QFile::ExeOther), QFile::Permissions());
        const qint64 pid = pidOf(name);
        QVERIFY(pid > 1);
        QCOMPARE(networkSockets(pid), QStringList());

        QmpSession session(CommandLine::sessionMonitorSocket(env.runtimeDir(name)));
        DisplayClient client(&session, env.runtimeDir(name));
        client.setListening(true);
        session.start();
        QTRY_VERIFY(!client.image().isNull());

        // Both show the same. SPICE has room for one viewer, so this one comes before the other.
        QCOMPARE(shell->run(u"echo 0 > /sys/class/graphics/fbcon/cursor_blink; printf 'both see this\\033[?25l' > /dev/tty1"_s).value_or(-1), 0);
        const QString file = env.workDir() + u"/spice.ppm"_s;
        QTRY_VERIFY_WITH_TIMEOUT(sameOverSpice(socket, file, client), 20000);

        const Outcome opened = env.tool({u"viewer"_s, name}, 20000, {{u"GDK_BACKEND"_s, u"wayland"_s}});
        QVERIFY2(opened.exitCode == 0, qPrintable(opened.err));
        // Screen, input and the main one at least.
        QTRY_VERIFY2_WITH_TIMEOUT(spiceChannels(name) >= 3, qPrintable(m_error), 20000);
        QCOMPARE(networkSockets(pid), QStringList());

        // What is typed in the other viewer arrives, and what is typed here too.
        QCOMPARE(shell->run(u"systemctl mask --now getty@tty1.service > /dev/null 2>&1; (timeout 60 cat /dev/tty1 > /tmp/typed &); sleep 0.5"_s).value_or(-1),
                 0);
        FakeInput input;
        QTRY_VERIFY(input.isActive());
        input.authenticate(u"test"_s, u"test"_s);
        QTest::qWait(1000);
        input.moveTo(QPointF(640, 420));
        input.click();
        for (const int code : {KEY_S, KEY_P, KEY_I, KEY_C, KEY_E, KEY_ENTER}) {
            input.combination({static_cast<uint32_t>(code)});
        }
        QTRY_COMPARE_WITH_TIMEOUT(shell->run(u"grep -q spice /tmp/typed"_s).value_or(-1), 0, 10000);
        for (const int code : {KEY_H, KEY_E, KEY_R, KEY_E, KEY_ENTER}) {
            client.sendCombination({static_cast<uint>(code)});
        }
        QTRY_COMPARE_WITH_TIMEOUT(shell->run(u"grep -q here /tmp/typed"_s).value_or(-1), 0, 10000);
        shell->close();

        // A running state can be saved with it on.
        const Outcome taken = env.tool({u"snapshot"_s, u"take"_s, name, u"state"_s, u"--state"_s});
        QVERIFY2(taken.exitCode == 0, qPrintable(taken.err));
        QCOMPARE(env.tool({u"stop"_s, name, u"--force"_s}).exitCode, 0);
        const Outcome restored = env.tool({u"snapshot"_s, u"restore"_s, name, u"state"_s, u"--yes"_s});
        QVERIFY2(restored.exitCode == 0, qPrintable(restored.err));
        QVERIFY(env.waitForState(name, u"running"_s, 60000));
        shell = SerialSession::open(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QCOMPARE(shell->run(u"grep -q here /tmp/typed"_s).value_or(-1), 0);
    }

    /// True when the picture that SPICE gives is the one of the built-in screen.
    static bool sameOverSpice(const QString &socket, const QString &file, const DisplayClient &client)
    {
        QFile::remove(file);
        QProcess tool;
        tool.start(u"spicy-screenshot"_s, {u"--uri=spice+unix://"_s + socket, u"--out-file="_s + file});
        if (!tool.waitForFinished(10000)) {
            tool.kill();
            tool.waitForFinished();
            return false;
        }
        QTest::qWait(100);
        const QImage theirs = QImage(file).convertToFormat(QImage::Format_RGB32);
        return !theirs.isNull() && theirs == client.image().convertToFormat(QImage::Format_RGB32);
    }

    // SHM-1: what one guest writes, the other one reads, and it is gone after both.
    void sharedMemory_data()
    {
        QTest::addColumn<QString>("machine");
        QTest::addColumn<QString>("firmware");
        QTest::addColumn<QString>("size");
        QTest::newRow("q35") << u"q35"_s << u"bios"_s << u"1024"_s;
        QTest::newRow("q35-uefi") << u"q35"_s << u"uefi"_s << u"1024"_s;
        QTest::newRow("i440fx") << u"i440fx"_s << u"bios"_s << u"64"_s;
    }

    void sharedMemory()
    {
        QFETCH(QString, machine);
        QFETCH(QString, firmware);
        QFETCH(QString, size);
        const QString one = u"one-"_s + QString::fromLatin1(QTest::currentDataTag());
        const QString two = u"two-"_s + QString::fromLatin1(QTest::currentDataTag());
        // The folder is the one of the user, so the name has to be one that nobody else has.
        const QString block = u"itest-%1"_s.arg(QCoreApplication::applicationPid());
        const QString file = Paths::memoryBlockDir() + u'/' + block;
        for (const QString &name : {one, two}) {
            const Status created = env.createVm(name, {u"--machine"_s, machine, u"--firmware"_s, firmware});
            QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
            QVERIFY2(set(name, u"shared-memory"_s, block + u':' + size), qPrintable(m_error));
        }
        QVERIFY(!QFileInfo::exists(file));
        Result<SerialSession> first = boot(one);
        QVERIFY2(first.has_value(), qPrintable(first ? QString() : first.error().fullText()));
        Result<SerialSession> second = boot(two);
        QVERIFY2(second.has_value(), qPrintable(second ? QString() : second.error().fullText()));
        QCOMPARE(QFileInfo(file).size(), size.toLongLong() * 1024 * 1024);

        // The card of ivshmem is 1af4:1110, and its memory is the third region.
        const QString program =
            u"cat > /tmp/block.py <<'END'\n"
            "import glob, mmap, sys\n"
            "for d in glob.glob('/sys/bus/pci/devices/*'):\n"
            "    if open(d + '/vendor').read().strip() == '0x1af4' and open(d + '/device').read().strip() == '0x1110':\n"
            "        open(d + '/enable', 'w').write('1')\n"
            "        with open(d + '/resource2', 'r+b') as f:\n"
            "            m = mmap.mmap(f.fileno(), %1 << 20)\n"
            "            if len(sys.argv) > 1:\n"
            "                m[-4096:-4096 + len(sys.argv[1])] = sys.argv[1].encode()\n"
            "            print('FOUND', m[-4096:-4086])\n"
            "END\n"_s.arg(size);
        QString output;
        QCOMPARE(first->run(program + u"python3 /tmp/block.py from-one--"_s, &output).value_or(-1), 0);
        QVERIFY2(output.contains(u"from-one--"_s), qPrintable(output));
        QCOMPARE(second->run(program + u"python3 /tmp/block.py"_s, &output).value_or(-1), 0);
        QVERIFY2(output.contains(u"from-one--"_s), qPrintable(output));
        first->close();
        second->close();

        const Outcome state = env.tool({u"snapshot"_s, u"take"_s, one, u"state"_s, u"--state"_s});
        QVERIFY2(state.exitCode != 0 && state.err.contains(u"shares memory"_s), qPrintable(state.err));
        QCOMPARE(env.tool({u"stop"_s, one}).exitCode, 0);
        QVERIFY(env.waitForState(one, u"stopped"_s, 60000));
        QVERIFY(QFileInfo::exists(file));
        QCOMPARE(env.tool({u"stop"_s, two}).exitCode, 0);
        QVERIFY(env.waitForState(two, u"stopped"_s, 60000));
        QTRY_VERIFY(!QFileInfo::exists(file));
    }

    // CRD-1: a reader with a card made of three invented certificates.
    void smartcard_data()
    {
        QTest::addColumn<QString>("usb");
        QTest::newRow("usb3") << u"xhci"_s;
        QTest::newRow("usb2") << u"ehci"_s;
    }

    void smartcard()
    {
        QFETCH(QString, usb);
        const QString cards = env.workDir() + u"/cards, "_s + usb;
        QVERIFY(QDir().mkpath(cards));
        const auto certutil = [&cards](const QStringList &arguments) {
            QProcess process;
            process.start(u"certutil"_s, QStringList{u"-d"_s, u"sql:"_s + cards} + arguments);
            return process.waitForFinished(30000) && process.exitCode() == 0;
        };
        const QString noise = env.workDir() + u"/noise"_s;
        QFile random(noise);
        QVERIFY(random.open(QIODevice::WriteOnly) && random.write(QByteArray(4096, 'x')) == 4096);
        random.close();
        QVERIFY(certutil({u"-N"_s, u"--empty-password"_s}));
        QVERIFY(certutil({u"-S"_s, u"-x"_s, u"-s"_s, u"CN=Invented CA"_s, u"-n"_s, u"ca"_s, u"-t"_s, u"TC,TC,TC"_s, u"-z"_s, noise}));
        int serial = 10;
        for (const QString &name : {u"id-cert"_s, u"signing-cert"_s, u"encryption-cert"_s}) {
            QVERIFY(certutil({u"-S"_s,
                              u"-m"_s,
                              QString::number(++serial),
                              u"-c"_s,
                              u"ca"_s,
                              u"-s"_s,
                              u"CN=Invented "_s + name,
                              u"-n"_s,
                              name,
                              u"-t"_s,
                              u",,"_s,
                              u"-z"_s,
                              noise}));
        }
        const QString name = u"card-"_s + usb;
        const Status created = env.createVm(name);
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        QVERIFY2(set(name, u"usb"_s, usb), qPrintable(m_error));
        QVERIFY2(set(name, u"smartcard"_s, cards), qPrintable(m_error));
        Result<SerialSession> shell = boot(name);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QString output;
        QCOMPARE(shell->run(u"grep -h . /sys/bus/usb/devices/*/product"_s, &output).value_or(-1), 0);
        QVERIFY2(output.contains(u"CCID"_s), qPrintable(output));
        if (qEnvironmentVariableIsSet("PVM_TEST_ONLINE")) {
            // The programs for cards are not in the image.
            QCOMPARE(
                shell
                    ->run(u"apt-get update > /dev/null 2>&1; DEBIAN_FRONTEND=noninteractive apt-get install -y opensc pcscd > /tmp/apt 2>&1"_s, nullptr, 200000)
                    .value_or(-1),
                0);
            QCOMPARE(shell->run(u"opensc-tool --name; pkcs11-tool --list-objects --type cert"_s, &output).value_or(-1), 0);
            for (const QString &subject : {u"CN=Invented id-cert"_s, u"CN=Invented signing-cert"_s, u"CN=Invented encryption-cert"_s}) {
                QVERIFY2(output.contains(subject), qPrintable(output));
            }
        }
    }
};

int main(int argc, char **argv)
{
    // Must happen before Qt looks at the environment.
    const QProcessEnvironment environment = Environment::instance().toolEnvironment();
    const QStringList names = environment.keys();
    for (const QString &name : names) {
        qputenv(name.toLocal8Bit().constData(), environment.value(name).toLocal8Bit());
    }
    Compositor &compositor = Compositor::instance();
    int result = 1;
    if (compositor.start()) {
        qputenv("WAYLAND_DISPLAY", compositor.socket().toLocal8Bit());
        qputenv("QT_QPA_PLATFORM", "wayland");
        qputenv("QT_QPA_PLATFORMTHEME", "");
        const QApplication application(argc, argv);
        LinksITest test;
        result = QTest::qExec(&test, argc, argv);
    } else {
        qWarning().noquote() << "The compositor did not start:" << compositor.log();
    }
    compositor.stopAll();
    return result;
}

#include "linksitest.moc"
