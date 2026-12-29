// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// A guest that sets itself up at its first start (CIN-1 to CIN-3), with the cloud image of Debian, which has cloud-init.

#include "itestsupport.h"

#include "config/vmstore.h"
#include "unattended/firststart.h"
#include "util/fileio.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTest>

using namespace PlasmaVm;
using namespace PlasmaVm::ITest;
using namespace Qt::StringLiterals;

namespace
{

constexpr QLatin1StringView Image("debian-13-generic-amd64.qcow2");
constexpr QLatin1StringView Key("ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIEXAMPLEEXAMPLEEXAMPLEEXAMPLEEXAMPLEEXAM sample@example.org");

/// Says on the serial console what became of the guest. The password is checked as a login does it.
constexpr QByteArrayView Report(R"sh(#!/bin/sh
{
echo
echo "PVM host $(hostname -f)"
echo "PVM user $(id -un sample) $(getent passwd sample | cut -d: -f7)"
echo "PVM key $(cut -d' ' -f1,3 /home/sample/.ssh/authorized_keys)"
perl -e '$h = (getpwnam("sample"))[1]; print "PVM password ", (crypt("invented secret", $h) eq $h ? "right" : "wrong"), "\n"'
su sample -c 'echo "invented secret" | sudo -S -p "" id -u' | sed 's/^/PVM root /'
echo "PVM address $(ip -br address show scope global | tr -s ' ')"
echo "PVM route $(ip route show default)"
echo "PVM dns $(resolvectl dns 2>/dev/null | tr '\n' ' ') $(grep nameserver /etc/resolv.conf | tr '\n' ' ')"
echo "PVM end"
} > /dev/ttyS0 2>&1
)sh");

} // namespace

class FirstStartITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();

    [[nodiscard]] QString console(const QString &name) const
    {
        return QString::fromUtf8(readFileLimited(env.serialLog(name), 16LL * 1024 * 1024).value_or(QByteArray()));
    }

private Q_SLOTS:
    void initTestCase()
    {
        if (const QString reason = env.unavailableReason(); !reason.isEmpty()) {
            QSKIP(qPrintable(reason));
        }
    }
    void cleanupTestCase()
    {
        env.destroyAll();
    }
    void cleanup()
    {
        env.stopAll();
    }

    void cloudImage()
    {
        if (!env.useImage(QString(Image))) {
            QSKIP("the cloud image of Debian is missing");
        }
        const QString name = u"cloud"_s;
        const Status created = env.createVm(name, {u"--os"_s, u"debian13"_s});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        const QString folder = env.folderOf(name);
        const QString key = env.workDir() + u"/key.pub"_s;
        const QString own = env.workDir() + u"/own.sh"_s;
        QVERIFY(writeFileAtomic(key, QByteArray(Key.data(), Key.size()) + '\n').has_value());
        QVERIFY(writeFileAtomic(own, Report.toByteArray()).has_value());
        const QStringList arguments{u"first-start"_s,
                                    name,
                                    u"--name"_s,
                                    u"cloud.example.org"_s,
                                    u"--user"_s,
                                    u"sample"_s,
                                    u"--ssh-key"_s,
                                    key,
                                    u"--password"_s,
                                    u"--password-stdin"_s,
                                    u"--address"_s,
                                    u"192.0.2.77/24"_s,
                                    u"--gateway"_s,
                                    u"192.0.2.1"_s,
                                    u"--dns"_s,
                                    u"192.0.2.53"_s,
                                    u"--config"_s,
                                    own};
        const Outcome prepared = env.tool(arguments, 60000, {}, "invented secret\n");
        QVERIFY2(prepared.exitCode == 0, qPrintable(prepared.err));
        QVERIFY(FirstStart::isPending(folder));
        // Only the hash is written down.
        for (const QString &file : QDir(folder).entryList(QDir::Files)) {
            QVERIFY2(!readFileLimited(QDir(folder).filePath(file), 64LL * 1024 * 1024).value_or(QByteArray()).contains("invented secret"), qPrintable(file));
        }

        const Outcome started = env.tool({u"start"_s, name}, 60000, {{u"PLASMA_VM_FIRST_START_SEC"_s, u"20"_s}});
        QVERIFY2(started.exitCode == 0, qPrintable(started.err));
        QVERIFY(env.waitForLog(name, QRegularExpression(u"PVM end"_s), env.bootTimeoutMs()));
        const QString log = console(name);
        for (const QString &line : {u"PVM host cloud.example.org"_s,
                                    u"PVM user sample /bin/bash"_s,
                                    u"PVM key ssh-ed25519 sample@example.org"_s,
                                    u"PVM password right"_s,
                                    u"PVM root 0"_s,
                                    u"192.0.2.77/24"_s,
                                    u"PVM route default via 192.0.2.1"_s,
                                    u"192.0.2.53"_s}) {
            QVERIFY2(log.contains(line), qPrintable(line + u"\n"_s + log.split(u'\n').filter(u"PVM "_s).join(u'\n')));
        }
        // CIN-2: out while it runs, and the drive is gone when it is off.
        QTRY_VERIFY_WITH_TIMEOUT(!FirstStart::isPending(folder), 60000);
        QVERIFY(!QFileInfo::exists(folder + u"/first-start.iso"_s));
        QCOMPARE(env.tool({u"stop"_s, name}).exitCode, 0);
        QTRY_COMPARE_WITH_TIMEOUT(env.state(name), u"stopped"_s, 60000);
        QTRY_VERIFY_WITH_TIMEOUT(VmStore::load(folder)->cdroms.isEmpty(), 10000);
        QVERIFY(!QFileInfo::exists(folder + u"/first-start.json"_s));

        // The second start is an ordinary one: the same account, and nothing runs again.
        const qsizetype before = console(name).size();
        QCOMPARE(env.tool({u"start"_s, name}).exitCode, 0);
        QVERIFY(QTest::qWaitFor(
            [this, &name, before] {
                const QString now = console(name);
                return (now.size() < before ? now : now.sliced(before)).contains(u"cloud login:"_s);
            },
            env.bootTimeoutMs()));
        QVERIFY(!console(name).sliced(console(name).size() < before ? 0 : before).contains(u"PVM end"_s));
    }
};

QTEST_GUILESS_MAIN(FirstStartITest)

#include "firststartitest.moc"
