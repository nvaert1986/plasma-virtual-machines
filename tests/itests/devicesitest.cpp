// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Guest boot tests for paths, the serial console and the probe (plan section 8,
// scenarios 16 to 18).

#include "itestsupport.h"

#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QProcess>
#include <QStandardPaths>
#include <QTest>
#include <QThread>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::ITest;

namespace
{

const QRegularExpression LoginPrompt(u"login: "_s);

/// Runs `plasma-vm console` on a pseudo terminal, which is what makes it interactive.
class ConsoleOnTerminal
{
public:
    explicit ConsoleOnTerminal(const QString &vmName)
    {
        const Environment &env = Environment::instance();
        m_process.setProcessEnvironment(env.toolEnvironment());
        m_process.setProcessChannelMode(QProcess::MergedChannels);
        // script(1) allocates the pseudo terminal; its own log goes nowhere.
        m_process.start(u"script"_s, {u"-qec"_s, QStringLiteral(PVM_CLI_BINARY) + u" console "_s + vmName, u"/dev/null"_s});
        m_process.waitForStarted(10000);
    }

    ~ConsoleOnTerminal()
    {
        if (m_process.state() != QProcess::NotRunning) {
            m_process.kill();
            m_process.waitForFinished(5000);
        }
    }

    ConsoleOnTerminal(const ConsoleOnTerminal &) = delete;
    ConsoleOnTerminal &operator=(const ConsoleOnTerminal &) = delete;

    void type(const QByteArray &bytes)
    {
        m_process.write(bytes);
        m_process.waitForBytesWritten(5000);
    }

    bool waitForOutput(const QString &text, int timeoutMs)
    {
        const QDeadlineTimer deadline(timeoutMs);
        while (!m_seen.contains(text) && !deadline.hasExpired()) {
            if (m_process.waitForReadyRead(500)) {
                m_seen += QString::fromUtf8(m_process.readAll());
            }
        }
        return m_seen.contains(text);
    }

    bool waitForExit(int timeoutMs)
    {
        return m_process.state() == QProcess::NotRunning || m_process.waitForFinished(timeoutMs);
    }

    [[nodiscard]] int exitCode() const
    {
        return m_process.exitCode();
    }

private:
    QProcess m_process;
    QString m_seen;
};

} // namespace

class DevicesITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();

private Q_SLOTS:
    void initTestCase()
    {
        ITEST_REQUIRE_ENVIRONMENT();
    }

    void cleanupTestCase()
    {
        env.destroyAll();
    }

    // Scenario 18 (PRB-1): the probe of the installed QEMU.
    void probe()
    {
        const QJsonObject version = env.tool({u"version"_s, u"--json"_s}).json();
        QVERIFY(!version.value("qemu"_L1).toString().isEmpty());
        const QJsonArray checks = env.tool({u"doctor"_s, u"--json"_s}).json().value("checks"_L1).toArray();
        bool qemuOk = false;
        for (const QJsonValue &check : checks) {
            if (check.toObject().value("id"_L1).toString() == u"qemu"_s) {
                qemuOk = check.toObject().value("level"_L1).toString() == u"ok"_s;
            }
        }
        QVERIFY(qemuOk);
    }

    // Scenario 16 (GEN-4): a VM location with a space, a comma, an equals sign and
    // non-ASCII characters, holding both the VM folder and its disk image.
    void awkwardPaths()
    {
        const QString odd = env.workDir() + u"/odd, pläce=x"_s;
        QVERIFY(QDir().mkpath(odd));
        QVERIFY(env.createVm(u"odd"_s, {u"--location"_s, odd}, odd).has_value());
        QVERIFY(QDir(odd + u"/odd"_s).exists());

        const Outcome started = env.tool({u"start"_s, u"odd"_s});
        QVERIFY2(started.exitCode == 0, qPrintable(started.err));
        // The serial log is written inside that folder, so reading the prompt from it
        // shows that the disk path and the log path both reached QEMU intact.
        const QString logPath = odd + u"/odd/logs/serial0.log"_s;
        const QDeadlineTimer deadline(env.bootTimeoutMs());
        QByteArray content;
        while (!content.contains("login: ") && !deadline.hasExpired()) {
            QThread::msleep(500);
            QFile log(logPath);
            if (log.open(QIODevice::ReadOnly)) {
                content = log.readAll();
            }
        }
        QVERIFY2(content.contains("login: "), "the guest did not boot from an awkwardly named folder");
        QCOMPARE(env.tool({u"stop"_s, u"odd"_s}).exitCode, 0);
    }

    // Scenario 17 (SER-2, SER-4).
    void console()
    {
        if (QStandardPaths::findExecutable(u"script"_s).isEmpty()) {
            QSKIP("script(1) is needed to give the console a terminal");
        }
        QVERIFY(env.createVm(u"con"_s).has_value());
        QCOMPARE(env.tool({u"start"_s, u"con"_s}).exitCode, 0);
        QVERIFY(env.waitForLog(u"con"_s, LoginPrompt, env.bootTimeoutMs()));

        {
            ConsoleOnTerminal first(u"con"_s);
            QVERIFY2(first.waitForOutput(u"Ctrl+]"_s, 15000), "the console did not announce itself");
            first.type("\r");
            QVERIFY2(first.waitForOutput(u"login:"_s, 30000), "nothing came back from the guest");

            // A second client is told the port is taken instead of hanging.
            const Outcome second = env.tool({u"console"_s, u"con"_s}, 20000);
            QCOMPARE(second.exitCode, 4);
            QVERIFY2(second.err.contains(u"in use"_s), qPrintable(second.err));

            // Ctrl+] leaves the console and the VM keeps running.
            first.type("\x1d");
            QVERIFY2(first.waitForExit(10000), "Ctrl+] did not end the console");
            QCOMPARE(first.exitCode(), 0);
        }
        QCOMPARE(env.state(u"con"_s), u"running"_s);

        // After the first client left, the port is free again.
        {
            ConsoleOnTerminal again(u"con"_s);
            QVERIFY(again.waitForOutput(u"Ctrl+]"_s, 15000));
            again.type("\x1d");
            QVERIFY(again.waitForExit(10000));
        }

        // A console on a port that does not exist, and on a stopped VM.
        QCOMPARE(env.tool({u"console"_s, u"con"_s, u"--serial"_s, u"3"_s}).exitCode, 3);
        QCOMPARE(env.tool({u"stop"_s, u"con"_s, u"--force"_s}).exitCode, 0);
        QCOMPARE(env.tool({u"console"_s, u"con"_s}).exitCode, 4);
    }
};

QTEST_GUILESS_MAIN(DevicesITest)

#include "devicesitest.moc"
