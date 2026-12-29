// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "config/forwardspec.h"
#include "host/qemuprobe.h"
#include "util/paths.h"
#include "util/process.h"

#include <QTest>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;

class UtilTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void sizes_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QChar>("defaultUnit");
        QTest::addColumn<qint64>("bytes");
        QTest::newRow("gigabytes") << u"20G"_s << QChar() << 20LL * 1024 * 1024 * 1024;
        QTest::newRow("megabytes") << u"512M"_s << QChar() << 512LL * 1024 * 1024;
        QTest::newRow("lower case") << u"4g"_s << QChar() << 4LL * 1024 * 1024 * 1024;
        QTest::newRow("kilobytes") << u"8K"_s << QChar() << 8192LL;
        QTest::newRow("terabytes") << u"2T"_s << QChar() << 2LL * 1024 * 1024 * 1024 * 1024;
        QTest::newRow("plain bytes") << u"4096"_s << QChar() << 4096LL;
        QTest::newRow("default unit") << u"2048"_s << QChar(u'M') << 2048LL * 1024 * 1024;
        QTest::newRow("unit overrides default") << u"3G"_s << QChar(u'M') << 3LL * 1024 * 1024 * 1024;
        QTest::newRow("surrounding space") << u" 1G "_s << QChar() << 1024LL * 1024 * 1024;
        QTest::newRow("not a number") << u"big"_s << QChar() << -1LL;
        QTest::newRow("negative") << u"-5G"_s << QChar() << -1LL;
        QTest::newRow("fraction") << u"1.5G"_s << QChar() << -1LL;
        QTest::newRow("unknown unit") << u"5X"_s << QChar() << -1LL;
        QTest::newRow("empty") << QString() << QChar() << -1LL;
        QTest::newRow("overflow") << u"99999999999T"_s << QChar() << -1LL;
    }

    void sizes()
    {
        QFETCH(QString, text);
        QFETCH(QChar, defaultUnit);
        QFETCH(qint64, bytes);
        const Result<qint64> parsed = parseSize(text, defaultUnit);
        if (bytes < 0) {
            QVERIFY(!parsed.has_value());
            QCOMPARE(parsed.error().code, ErrorCode::Usage);
        } else {
            QVERIFY(parsed.has_value());
            QCOMPARE(*parsed, bytes);
        }
    }

    void shellQuoting()
    {
        QCOMPARE(shellQuote({u"qemu"_s, u"-m"_s, u"2048M"_s}), u"qemu -m 2048M"_s);
        QCOMPARE(shellQuote({u"a b"_s}), u"'a b'"_s);
        QCOMPARE(shellQuote({u"it's"_s}), u"'it'\\''s'"_s);
        QCOMPARE(shellQuote({u"a\n"_s}), u"'a\n'"_s);
        QCOMPARE(shellQuote({QString()}), u"''"_s);
        QCOMPARE(shellQuote({u"$(reboot)"_s, u"a;b"_s}), u"'$(reboot)' 'a;b'"_s);
    }

    void forwards_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("canonical");
        QTest::newRow("short form") << u"tcp:2222:22"_s << u"tcp:127.0.0.1:2222:22"_s;
        QTest::newRow("with address") << u"udp:192.0.2.7:5353:53"_s << u"udp:192.0.2.7:5353:53"_s;
        QTest::newRow("all interfaces") << u"tcp:0.0.0.0:8080:80"_s << u"tcp:0.0.0.0:8080:80"_s;
        QTest::newRow("IPv6") << u"tcp:[::1]:8080:80"_s << u"tcp:[::1]:8080:80"_s;
        QTest::newRow("no protocol") << u"2222:22"_s << QString();
        QTest::newRow("unknown protocol") << u"sctp:1:2"_s << QString();
        QTest::newRow("port zero") << u"tcp:0:22"_s << QString();
        QTest::newRow("port too high") << u"tcp:70000:22"_s << QString();
        QTest::newRow("host name") << u"tcp:localhost:2222:22"_s << QString();
        QTest::newRow("IPv6 without brackets") << u"tcp:::1:8080:80"_s << QString();
        QTest::newRow("bad address") << u"tcp:999.1.1.1:1:2"_s << QString();
        QTest::newRow("trailing text") << u"tcp:2222:22x"_s << QString();
        QTest::newRow("empty") << QString() << QString();
    }

    void forwards()
    {
        QFETCH(QString, text);
        QFETCH(QString, canonical);
        const Result<PortForward> parsed = parsePortForward(text);
        if (canonical.isEmpty()) {
            QVERIFY(!parsed.has_value());
            QCOMPARE(parsed.error().code, ErrorCode::Usage);
            return;
        }
        QVERIFY(parsed.has_value());
        QCOMPARE(formatPortForward(*parsed), canonical);
        // The canonical form parses to the same forward.
        QCOMPARE(*parsePortForward(canonical), *parsed);
    }

    void unitNames()
    {
        const QUuid uuid = QUuid::fromString(u"6f1c2a0e-3b5d-4c8e-9a41-2d7e5b90c113"_s);
        QCOMPARE(Paths::uuidText(uuid), u"6f1c2a0e-3b5d-4c8e-9a41-2d7e5b90c113"_s);
        qunsetenv("PLASMA_VM_UNIT_PREFIX");
        QCOMPARE(Paths::unitName(uuid), u"plasma-vm-6f1c2a0e-3b5d-4c8e-9a41-2d7e5b90c113.service"_s);
        qputenv("PLASMA_VM_UNIT_PREFIX", "pvm-test-");
        QCOMPARE(Paths::unitName(uuid), u"pvm-test-6f1c2a0e-3b5d-4c8e-9a41-2d7e5b90c113.service"_s);
        qunsetenv("PLASMA_VM_UNIT_PREFIX");
    }

    // CHK-3: the longest socket path of a VM fits in a socket address.
    void runtimePathsFit()
    {
        const QByteArray saved = qgetenv("XDG_RUNTIME_DIR");
        // The longest numeric user identifier gives the longest usual runtime directory.
        qputenv("XDG_RUNTIME_DIR", "/run/user/4294967295");
        const QString base = u"/run/user/4294967295/plasma-virtual-machines/6f1c2a0e-3b5d-4c8e-9a41-2d7e5b90c113"_s;
        // Longest socket name the generator uses: a network card with a three digit number.
        QVERIFY((base + u"/net999.sock"_s).size() <= Paths::MaxSocketPathLength);
        QVERIFY((base + u"/qmp-ctl.sock"_s).size() <= Paths::MaxSocketPathLength);
        qputenv("XDG_RUNTIME_DIR", saved);
    }

    void missingRuntimeDirIsAnError()
    {
        const QByteArray saved = qgetenv("XDG_RUNTIME_DIR");
        qunsetenv("XDG_RUNTIME_DIR");
        const Result<QString> base = Paths::runtimeBaseDir();
        QVERIFY(!base.has_value());
        QCOMPARE(base.error().code, ErrorCode::Preflight);
        qputenv("XDG_RUNTIME_DIR", saved);
    }

    void programOverride()
    {
        qputenv("PLASMA_VM_PASST", "/nonexistent/passt");
        QVERIFY(Paths::passtBinary().isEmpty());
        qputenv("PLASMA_VM_PASST", "/bin/sh");
        QCOMPARE(Paths::passtBinary(), u"/bin/sh"_s);
        qunsetenv("PLASMA_VM_PASST");
        // POL-5: the tests are built with the helpers beside them.
        qunsetenv("PLASMA_VM_LAUNCHER");
        QCOMPARE(QFileInfo(Paths::launcherBinary()).path(), QFileInfo(QCoreApplication::applicationFilePath()).canonicalPath());
        qputenv("PLASMA_VM_LAUNCHER", "/nonexistent/launcher");
        QVERIFY(Paths::launcherBinary().isEmpty());
        qunsetenv("PLASMA_VM_LAUNCHER");
    }

    void runProcessCapturesOutput()
    {
        const Result<ProcessOutput> output = runProcess(u"/bin/sh"_s, {u"-c"_s, u"echo out; echo err >&2; exit 3"_s});
        QVERIFY(output.has_value());
        QCOMPARE(output->exitCode, 3);
        QCOMPARE(output->standardOutput, QByteArray("out\n"));
        QCOMPARE(output->standardError, QByteArray("err\n"));
        QVERIFY(!runProcess(u"/nonexistent/program"_s, {}).has_value());
        QCOMPARE(runProcess(u"/bin/sh"_s, {u"-c"_s, u"sleep 5"_s}, 200).error().code, ErrorCode::Timeout);
    }

    // PRB-1 parsing helpers.
    void netdevHelp()
    {
        const QStringList names = QemuProbe::parseHelpList("Available netdev backend types:\nsocket\nstream\ndgram\nuser\ntap\npasst\n\n");
        QCOMPARE(names, (QStringList{u"dgram"_s, u"passt"_s, u"socket"_s, u"stream"_s, u"tap"_s, u"user"_s}));
        QVERIFY(QemuProbe::parseHelpList("").isEmpty());
    }

    // ADV-3.
    void cpuHelp()
    {
        const QByteArray text =
            "Available CPUs:\n  486   (alias)\n\nRecognized CPUID flags:\n  sse4.1 aes kvmclock kvmclock\n  vmx-ept-1gb Bad,name\n\nother:\n  no\n";
        QCOMPARE(QemuProbe::parseCpuFunctions(text), (QStringList{u"aes"_s, u"kvmclock"_s, u"sse4.1"_s, u"vmx-ept-1gb"_s}));
        QVERIFY(QemuProbe::parseCpuFunctions("").isEmpty());
        QVERIFY(QemuProbe::parseCpuFunctions("Recognized CPUID flags:").isEmpty());
    }

    void qemuInfo()
    {
        QemuInfo info;
        info.version = QVersionNumber(10, 2, 3);
        info.machines = {{u"pc-q35-9.2"_s, false},
                         {u"pc-q35-10.2"_s, false},
                         {u"pc-q35-10.1"_s, false},
                         {u"pc-q35-11.0"_s, true},
                         {u"q35"_s, false},
                         {u"pc-i440fx-10.2"_s, false},
                         {u"pc-q35-6.2"_s, true}};
        info.devices = {u"virtio-blk-pci"_s, u"virtio-net-pci"_s};
        info.netdevs = {u"stream"_s};
        info.audiodevs = {u"none"_s, u"pipewire"_s};
        info.cpuFunctions = {u"aes"_s, u"sse4.1"_s};
        info.hypervFunctions = {u"hv-crash"_s};

        // The newest type that is not deprecated; 10.2 beats 9.2 numerically, not as text.
        QCOMPARE(info.newestMachine(Chipset::Q35), u"pc-q35-10.2"_s);
        QVERIFY(info.hasMachine(u"pc-q35-9.2"_s));
        QVERIFY(!info.hasMachine(u"pc-q35-5.0"_s));
        QVERIFY(info.isMachineDeprecated(u"pc-q35-6.2"_s));
        QVERIFY(!info.isMachineDeprecated(u"pc-q35-10.2"_s));
        QVERIFY(info.hasDevice(u"virtio-net-pci"_s));
        QVERIFY(info.hasNetdev(u"stream"_s));
        QCOMPARE(info.newestMachine(Chipset::I440fx), u"pc-i440fx-10.2"_s);
        QVERIFY(info.hasPipeWire());

        const Result<QemuInfo> parsed = QemuInfo::fromJson(info.toJson());
        QVERIFY(parsed.has_value());
        QCOMPARE(*parsed, info);
        QVERIFY(!QemuInfo::fromJson("{}").has_value());
        // Stored by version 0.8.0, which did not ask for the processor functions.
        QVERIFY(!QemuInfo::fromJson(R"({"version":"10.2.3","machines":[],"audiodevs":[]})").has_value());
        QVERIFY(!QemuInfo::fromJson("nonsense").has_value());
        QVERIFY(QemuInfo().newestMachine(Chipset::Q35).isEmpty());
    }
};

QTEST_GUILESS_MAIN(UtilTest)

#include "utiltest.moc"
