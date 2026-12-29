// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Typing a text into a guest, and templates with virtual machines made from them (specification 012).

#include "itestsupport.h"

#include "config/vmstore.h"

#include <QProcess>
#include <QRegularExpression>
#include <QTest>
#include <QThread>

#include <csignal>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::ITest;

namespace
{

const QRegularExpression LoginPrompt(u"login: "_s);

/// The keys of a German keyboard that the test uses. The guest has no loadkeys, so Perl tells the kernel (KDSKBENT): the
/// table (plain, shift, AltGr), the key and its meaning.
constexpr QLatin1StringView GermanKeys(
    "perl -e 'open(T, \"+<\", \"/dev/tty1\") or die; for (qw(0:21:b7a 1:21:b5a 0:44:b79 1:44:b59 1:3:22 1:8:2f 2:8:7b 1:9:28 2:9:5b "
    "1:10:29 2:10:5d 1:11:3d 2:11:7d 0:12:df 1:12:3f 2:12:5c 0:53:2d 1:53:5f 0:100:701 1:100:701 2:100:701)) "
    "{ ($t, $k, $v) = split /:/; $e = pack(\"CCS\", $t, $k, hex $v); ioctl(T, 0x4B47, $e) or die $! } print \"loaded\"'");

} // namespace

class QuickITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();

    [[nodiscard]] bool starts(const QString &name) const
    {
        const Outcome started = env.tool({u"start"_s, name});
        if (started.exitCode != 0) {
            qWarning("%s", qPrintable(started.err));
        }
        return started.exitCode == 0 && env.waitForLog(name, LoginPrompt, env.bootTimeoutMs());
    }

    /// Only what the command wrote. The terminal also gives back the command itself, in which the quotes keep the mark apart.
    static QString outputOf(const QString &name, const QString &command)
    {
        Result<SerialSession> shell = SerialSession::open(name);
        QString output;
        if (!shell || shell->run(u"echo __OUT''PUT__; "_s + command, &output).value_or(-1) != 0) {
            return {};
        }
        const QString mark = u"__OUTPUT__"_s;
        const qsizetype start = output.indexOf(mark);
        return start < 0 ? QString() : output.sliced(start + mark.size(), output.lastIndexOf(u"__RC="_s) - start - mark.size()).trimmed();
    }

    /// Lets the guest write what is typed on its screen into a file, until the line `end`.
    static bool listen(const QString &name)
    {
        return !outputOf(name,
                         u"rm -f /root/typed; systemctl stop getty@tty1; chvt 1; "
                         "(setsid sh -c 'stty -echo; while IFS= read -r line; do [ \"$line\" = end ] && break; printf \"%s\\\\n\" \"$line\"; done > "
                         "/root/typed.new; "
                         "mv /root/typed.new /root/typed' < /dev/tty1 > /dev/null 2>&1 &) ; sleep 1; echo ready"_s)
                    .isEmpty();
    }
    static QByteArray typed(const QString &name)
    {
        return QByteArray::fromBase64(
            outputOf(name, u"for i in $(seq 20); do [ -f /root/typed ] && break; sleep 0.5; done; base64 -w0 /root/typed"_s).toLatin1());
    }

private Q_SLOTS:
    void initTestCase()
    {
        ITEST_REQUIRE_ENVIRONMENT();
    }

    void cleanupTestCase()
    {
        env.destroyAll();
    }

    // KEY-1 to KEY-6: every character arrives, also of a long text and with another layout.
    void typing()
    {
        const QString name = u"typing"_s;
        const Status created = env.createVm(name, {});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        QVERIFY(starts(name));

        QByteArray text;
        for (char character = '!'; character <= '~'; ++character) {
            text += character;
        }
        text += "\n";
        for (int line = 0; line < 30; ++line) {
            text += "Line " + QByteArray::number(line) + ": The Quick Brown Fox (jumps) over_the {lazy} dog; 100% & more\n";
        }
        QVERIFY(listen(name));
        const Outcome done = env.tool({u"type"_s, name, u"--layout"_s, u"us"_s}, 240000, {}, text + "end\n\n");
        QVERIFY2(done.exitCode == 0, qPrintable(done.err));
        QCOMPARE(typed(name), text);

        // Ctrl+C in the middle of a capital leaves no key down (KEY-6).
        for (int attempt = 0; attempt < 4; ++attempt) {
            QVERIFY(listen(name));
            QProcess process;
            process.setProcessEnvironment(env.toolEnvironment());
            process.start(QStringLiteral(PVM_CLI_BINARY), {u"type"_s, name, QString(3000, u'W')});
            QVERIFY(process.waitForStarted());
            QThread::msleep(static_cast<unsigned long>(1200 + attempt * 7));
            QCOMPARE(::kill(static_cast<pid_t>(process.processId()), SIGINT), 0);
            QVERIFY(process.waitForFinished(5000));
            QCOMPARE(env.tool({u"type"_s, name}, 60000, {}, "\nsmall\nend\n\n").exitCode, 0);
            const QList<QByteArray> lines = typed(name).split('\n');
            QVERIFY2(lines.size() >= 2 && lines.at(0).startsWith("WWW") && lines.at(0).size() < 3000, lines.value(0).left(40).constData());
            QCOMPARE(lines.at(1), QByteArray("small"));
        }

        QCOMPARE(outputOf(name, GermanKeys), u"loaded"_s);
        QVERIFY(listen(name));
        const QByteArray german = "zebra Yacht {x} [y] a\\b \"quoted\" (1) 7/8 = why?\n";
        QCOMPARE(env.tool({u"type"_s, name, u"--layout"_s, u"de"_s}, 60000, {}, german + "end\n\n").exitCode, 0);
        QCOMPARE(typed(name), german);
        QCOMPARE(VmStore::load(env.folderOf(name))->input.keyboardLayout, u"de"_s);
    }

    // TPL-1 to TPL-5: two virtual machines from one template run together and are different computers.
    void templates()
    {
        const Status created = env.createVm(u"start"_s, {});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        // A disk of its own, because the image of the test belongs to all tests.
        const Outcome full = env.tool({u"clone"_s, u"start"_s, u"base"_s}, 600000);
        QVERIFY2(full.exitCode == 0, qPrintable(full.err));
        env.adopt(u"base"_s);
        QVERIFY(starts(u"base"_s));
        QCOMPARE(outputOf(u"base"_s, u"echo prepared > /root/mark; truncate -s 0 /etc/machine-id; rm -f /var/lib/dbus/machine-id; sync; echo ok"_s), u"ok"_s);
        QVERIFY(env.tool({u"template"_s, u"make"_s, u"base"_s, u"--yes"_s}).exitCode != 0);
        QCOMPARE(env.tool({u"stop"_s, u"base"_s}).exitCode, 0);
        const Outcome made = env.tool({u"template"_s, u"make"_s, u"base"_s, u"--yes"_s});
        QVERIFY2(made.exitCode == 0, qPrintable(made.err));
        QVERIFY(env.tool({u"start"_s, u"base"_s}).exitCode != 0);

        const Outcome one = env.tool({u"template"_s, u"new"_s, u"base"_s, u"one"_s, u"--cores"_s, u"1"_s});
        QVERIFY2(one.exitCode == 0, qPrintable(one.err));
        env.adopt(u"one"_s);
        const Outcome two = env.tool({u"template"_s, u"new"_s, u"base"_s, u"two"_s, u"--cores"_s, u"2"_s});
        QVERIFY2(two.exitCode == 0, qPrintable(two.err));
        env.adopt(u"two"_s);
        QVERIFY(starts(u"one"_s) && starts(u"two"_s));
        QCOMPARE(outputOf(u"one"_s, u"nproc"_s), u"1"_s);
        QCOMPARE(outputOf(u"two"_s, u"nproc"_s), u"2"_s);
        for (const QString &command : {u"cat /etc/machine-id"_s, u"cat /sys/class/net/e*/address"_s, u"cat /sys/class/dmi/id/product_uuid"_s}) {
            const QString first = outputOf(u"one"_s, command);
            const QString second = outputOf(u"two"_s, command);
            QVERIFY2(first.size() > 10 && second.size() > 10 && first != second, qPrintable(command + u": "_s + first + u' ' + second));
        }
        QCOMPARE(outputOf(u"one"_s, u"cat /root/mark; echo one > /root/mark; sync"_s), u"prepared"_s);
        QCOMPARE(outputOf(u"two"_s, u"cat /root/mark"_s), u"prepared"_s);

        // What was made goes on while the template becomes a virtual machine again.
        QCOMPARE(env.tool({u"template"_s, u"undo"_s, u"base"_s}).exitCode, 0);
        QVERIFY(starts(u"base"_s));
        QCOMPARE(outputOf(u"base"_s, u"cat /root/mark"_s), u"prepared"_s);
        QCOMPARE(outputOf(u"one"_s, u"cat /root/mark"_s), u"one"_s);
    }
};

QTEST_GUILESS_MAIN(QuickITest)

#include "quickitest.moc"
