// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Guest boot tests of sound (TST-14, TST-16). The output goes to a PipeWire that this test
// starts itself, whose only device throws everything away: nothing is ever heard.

#include "guestsound.h"
#include "itestsupport.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>
#include <QThread>

#include <algorithm>

using namespace PlasmaVm;
using namespace PlasmaVm::ITest;
using namespace Qt::StringLiterals;

namespace
{

constexpr QLatin1StringView PipeWireConfig(R"(
context.properties = { core.daemon = true core.name = pipewire-0 }
context.spa-libs = { audio.convert.* = audioconvert/libspa-audioconvert support.* = support/libspa-support }
context.modules = [
    { name = libpipewire-module-protocol-native }
    { name = libpipewire-module-metadata }
    { name = libpipewire-module-spa-node-factory }
    { name = libpipewire-module-client-node }
    { name = libpipewire-module-access }
    { name = libpipewire-module-adapter }
    { name = libpipewire-module-link-factory }
]
context.objects = [
    { factory = metadata args = { metadata.name = default } }
    { factory = adapter args = {
        factory.name = support.null-audio-sink
        node.name = test-sink
        media.class = Audio/Sink
        object.linger = true
        audio.position = [ FL FR ]
        adapter.auto-port-config = { mode = dsp monitor = true position = preserve }
    } }
]
)");

} // namespace

class SoundITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();
    QProcess m_daemon;

    /// Runs one of the PipeWire tools against the daemon of this test.
    QByteArray pw(const QString &program, const QStringList &arguments, int timeoutMs = 10000)
    {
        QProcess process;
        process.setProcessEnvironment(env.toolEnvironment());
        process.start(program, arguments);
        if (!process.waitForFinished(timeoutMs)) {
            process.terminate();
            process.waitForFinished(5000);
        }
        return process.readAllStandardOutput();
    }

    /// The nodes with their name and kind, without those of the test itself.
    QList<QJsonObject> qemuNodes()
    {
        QList<QJsonObject> nodes;
        const QJsonArray objects = QJsonDocument::fromJson(pw(u"pw-dump"_s, {u"--no-colors"_s})).array();
        for (const auto &entry : objects) {
            const QJsonObject object = entry.toObject();
            const QJsonObject properties = object.value("info"_L1).toObject().value("props"_L1).toObject();
            if (object.value("type"_L1).toString().endsWith("Interface:Node"_L1) && properties.value("media.class"_L1).toString().startsWith("Stream/"_L1)) {
                nodes.append(properties);
            }
        }
        return nodes;
    }

private Q_SLOTS:
    void initTestCase()
    {
        ITEST_REQUIRE_ENVIRONMENT();
        for (const QString &program : {u"pipewire"_s, u"pw-dump"_s, u"pw-link"_s, u"pw-record"_s}) {
            if (QStandardPaths::findExecutable(program).isEmpty()) {
                QSKIP(qPrintable(program + u" is not installed"_s));
            }
        }
        QVERIFY(QDir().mkpath(env.pipewireDir()));
        QFile config(env.workDir() + u"/pipewire.conf"_s);
        QVERIFY(config.open(QIODevice::WriteOnly));
        config.write(PipeWireConfig.data(), PipeWireConfig.size());
        config.close();
        m_daemon.setProcessEnvironment(env.toolEnvironment());
        m_daemon.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        m_daemon.start(u"pipewire"_s, {u"-c"_s, config.fileName()});
        QVERIFY(m_daemon.waitForStarted());
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(env.pipewireDir() + u"/pipewire-0"_s), 5000);
        QTRY_VERIFY_WITH_TIMEOUT(pw(u"pw-link"_s, {u"-i"_s}).contains("test-sink:playback_FL"), 5000);
    }

    void cleanup()
    {
        env.stopAll();
    }

    void cleanupTestCase()
    {
        env.destroyAll();
        if (m_daemon.state() != QProcess::NotRunning) {
            m_daemon.terminate();
            m_daemon.waitForFinished(5000);
        }
    }

    void plays_data()
    {
        QTest::addColumn<QString>("model");
        QTest::newRow("hda") << u"hda"_s;
        QTest::newRow("ac97") << u"ac97"_s;
        QTest::newRow("es1370") << u"es1370"_s;
    }

    // SND-1, SND-2, SND-3.
    void plays()
    {
        QFETCH(QString, model);
        const Status created = env.createVm(model, {u"--sound"_s, model, u"--sound-output"_s, u"pipewire"_s});
        QVERIFY2(created.has_value(), qPrintable(created ? QString() : created.error().fullText()));
        const Outcome started = env.tool({u"start"_s, model});
        QVERIFY2(started.exitCode == 0, qPrintable(started.err));
        QVERIFY2(!started.err.contains(u"PipeWire"_s), qPrintable(started.err));
        QVERIFY(env.waitForLog(model, QRegularExpression(u"login: "_s), env.bootTimeoutMs()));
        Result<SerialSession> shell = SerialSession::open(model);
        QVERIFY2(shell.has_value(), qPrintable(shell ? QString() : shell.error().fullText()));
        QString output;
        // A loud square wave through the OSS interface, which needs no program in the guest.
        QCOMPARE(*shell->run(u"modprobe snd-pcm-oss && udevadm settle && test -c /dev/dsp"_s, &output), 0);
        QCOMPARE(
            *shell->run(
                u"for i in $(seq 40); do printf '\\360\\360\\360\\360\\360\\360\\360\\360\\020\\020\\020\\020\\020\\020\\020\\020'; done > /tmp/w; for i in $(seq 8); do cat /tmp/w /tmp/w > /tmp/v; mv /tmp/v /tmp/w; done"_s,
                &output),
            0);
        QCOMPARE(*shell->run(u"(cat /tmp/w > /dev/dsp) & true"_s, &output), 0);

        QTRY_VERIFY_WITH_TIMEOUT(!qemuNodes().isEmpty(), 10000);
        QThread::msleep(500);
        const QList<QJsonObject> nodes = qemuNodes();
        for (const QJsonObject &node : nodes) {
            QVERIFY2(node.value("media.class"_L1).toString() == u"Stream/Output/Audio"_s, QJsonDocument(node).toJson().constData());
        }
        // Nothing connects the two by itself here, because no session manager is running.
        const QByteArray ports = pw(u"pw-link"_s, {u"-o"_s});
        const QList<QByteArray> lines = ports.split('\n');
        const auto port = std::ranges::find_if(lines, [](const QByteArray &line) {
            return line.endsWith("_FL") && !line.startsWith("test-sink");
        });
        QVERIFY2(port != lines.end(), ports.constData());
        (void)pw(u"pw-link"_s, {QString::fromUtf8(*port), u"test-sink:playback_FL"_s});

        // SND-6: a muted VM gives no sound at all.
        qputenv("PIPEWIRE_RUNTIME_DIR", env.pipewireDir().toUtf8());
        qunsetenv("PIPEWIRE_REMOTE");
        GuestSound sound;
        sound.start();
        const QUuid vm(env.uuid(model));
        QTRY_VERIFY(sound.isAvailable(vm));
        for (const bool muted : {true, false}) {
            sound.setMuted(vm, muted);
            QTRY_COMPARE(sound.isMuted(vm), muted);
            const QString recording = env.workDir() + u'/' + model + u".raw"_s;
            QProcess recorder;
            recorder.setProcessEnvironment(env.toolEnvironment());
            recorder.start(u"pw-record"_s,
                           {u"--raw"_s,
                            u"--format"_s,
                            u"s16"_s,
                            u"--channels"_s,
                            u"1"_s,
                            u"--target"_s,
                            u"0"_s,
                            u"-P"_s,
                            u"{ node.name = test-recorder adapter.auto-port-config = { mode = dsp } }"_s,
                            recording});
            QVERIFY(recorder.waitForStarted());
            QTRY_VERIFY_WITH_TIMEOUT(pw(u"pw-link"_s, {u"-i"_s}).contains("test-recorder:"), 5000);
            const QList<QByteArray> inputs = pw(u"pw-link"_s, {u"-i"_s}).split('\n');
            const auto input = std::ranges::find_if(inputs, [](const QByteArray &line) {
                return line.startsWith("test-recorder:");
            });
            QVERIFY(input != inputs.end());
            (void)pw(u"pw-link"_s, {u"test-sink:monitor_FL"_s, QString::fromUtf8(*input)});
            QThread::msleep(2000);
            recorder.terminate();
            QVERIFY(recorder.waitForFinished(5000));

            QFile file(recording);
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QByteArray samples = file.readAll();
            int loudest = 0;
            for (qsizetype i = 0; i + 1 < samples.size(); i += 2) {
                qint16 sample = 0;
                memcpy(&sample, samples.constData() + i, 2);
                loudest = std::max(loudest, std::abs(int(sample)));
            }
            qInfo("%lld samples, loudest %d", qint64(samples.size() / 2), loudest);
            QVERIFY(samples.size() > 20000);
            QVERIFY2(muted ? loudest == 0 : loudest > 100, muted ? "the muted machine can be heard" : "nothing can be heard");
        }

        // The guest does not get to listen.
        QCOMPARE(*shell->run(u"(timeout 2 head -c 8000 /dev/dsp | od -An -tu1 -v | tr -s ' ' '\\n' | sort -u | wc -l) 2>/dev/null"_s, &output), 0);
        const QList<QJsonObject> after = qemuNodes();
        QVERIFY(std::ranges::none_of(after, [](const QJsonObject &node) {
            return node.value("media.class"_L1).toString().startsWith("Stream/Input"_L1) && node.value("node.name"_L1).toString() != u"test-recorder"_s;
        }));
        shell->close();
    }

    // SND-5 to SND-7: named after the VM, muted at once, and a microphone only when it is switched on.
    void nameMuteAndMicrophone()
    {
        const QString name = u"named"_s;
        QVERIFY(env.createVm(name, {u"--sound"_s, u"hda"_s, u"--sound-output"_s, u"pipewire"_s}).has_value());
        QCOMPARE(env.tool({u"set"_s, name, u"microphone"_s, u"on"_s}).exitCode, 0);
        const QUuid vm(env.uuid(name));
        // This program looks for the PipeWire of the test as well, and not for the one of the user.
        qputenv("PIPEWIRE_RUNTIME_DIR", env.pipewireDir().toUtf8());
        qunsetenv("PIPEWIRE_REMOTE");
        GuestSound sound;
        GuestSound other;
        QSignalSpy changed(&sound, &GuestSound::changed);
        sound.start();
        other.start();
        QVERIFY(!sound.isAvailable(vm));
        const Outcome started = env.tool({u"start"_s, name});
        QVERIFY2(started.exitCode == 0, qPrintable(started.err));
        QTRY_VERIFY_WITH_TIMEOUT(sound.isAvailable(vm) && other.isAvailable(vm), 20000);
        QVERIFY(!changed.isEmpty() && changed.constFirst().constFirst().toUuid() == vm);
        QVERIFY(!sound.isMuted(vm));

        QStringList kinds;
        const QList<QJsonObject> nodes = qemuNodes();
        for (const QJsonObject &node : nodes) {
            QCOMPARE(node.value("media.name"_L1).toString(), name);
            QCOMPARE(node.value("application.name"_L1).toString(), name);
            kinds.append(node.value("media.class"_L1).toString());
        }
        kinds.sort();
        QCOMPARE(kinds, (QStringList{u"Stream/Input/Audio"_s, u"Stream/Output/Audio"_s}));

        // What one program does, the other one sees: here it stands for the volume settings of Plasma.
        sound.setMuted(vm, true);
        QTRY_VERIFY(sound.isMuted(vm) && other.isMuted(vm));
        other.setMuted(vm, false);
        QTRY_VERIFY(!sound.isMuted(vm) && !other.isMuted(vm));
        sound.setMuted(vm, true);
        QTRY_VERIFY(sound.isMuted(vm));

        // The choice also counts for the stream that the next start makes.
        QCOMPARE(env.tool({u"stop"_s, name, u"--force"_s}).exitCode, 0);
        QTRY_VERIFY(!sound.isAvailable(vm));
        QCOMPARE(env.tool({u"start"_s, name}).exitCode, 0);
        QTRY_VERIFY_WITH_TIMEOUT(sound.isMuted(vm), 20000);
    }

    // SND-4.
    void withoutPipeWire()
    {
        QVERIFY(env.createVm(u"silent"_s, {u"--sound"_s, u"hda"_s, u"--sound-output"_s, u"pipewire"_s}).has_value());
        const QString empty = env.workDir() + u"/no-pipewire"_s;
        QVERIFY(QDir().mkpath(empty));
        const Outcome started = env.tool({u"start"_s, u"silent"_s}, 60000, {{u"PIPEWIRE_RUNTIME_DIR"_s, empty}});
        QVERIFY2(started.exitCode == 0, qPrintable(started.err));
        QVERIFY2(started.err.contains(u"PipeWire"_s), qPrintable(started.err));
        QCOMPARE(env.state(u"silent"_s), u"running"_s);
    }
};

QTEST_GUILESS_MAIN(SoundITest)

#include "sounditest.moc"
