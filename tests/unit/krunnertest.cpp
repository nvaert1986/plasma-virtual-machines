// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// What KRunner is answered (KRU-1 to KRU-3). It asks itself, and never takes the name that KRunner of the desktop asks (TST-48).

#include "testsupport.h"

#include "config/vmstore.h"
#include "lifecycle/krunner.h"
#include "manage/inventory.h"

#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusReply>
#include <QDir>
#include <QElapsedTimer>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <limits>
#include <unistd.h>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::TestSupport;

class KRunnerTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        const Result<Inventory> inventory = Inventory::load();
        QVERIFY(inventory.has_value());
        const QDir location(inventory->defaultLocation());
        for (int i = 0; i < 50; ++i) {
            VmConfig config = sampleConfig();
            config.uuid = QUuid::createUuid();
            config.name = i == 0 ? u"web"_s : (i == 1 ? u"Webshop"_s : (i == 2 ? u"old-web"_s : u"machine-%1"_s.arg(i)));
            config.isTemplate = i == 2;
            const Result<QString> made = VmStore::create(location.filePath(u"vm%1"_s.arg(i)), config).transform([&config] {
                return config.uuid.toString(QUuid::WithoutBraces);
            });
            QVERIFY2(made.has_value(), qPrintable(made ? QString() : made.error().fullText()));
            m_ids.append(*made);
        }
        QCOMPARE(Inventory::load()->discovery.vms.size(), 50);
    }

    // KRU-1: the best one first, and a start only for what can start.
    void finds()
    {
        Runner runner(m_open);
        const RunnerMatches matches = runner.Match(u" WEB "_s);
        QCOMPARE(matches.size(), 3);
        QCOMPARE(matches.at(0).text, u"web"_s);
        QCOMPARE(matches.at(1).text, u"Webshop"_s);
        QCOMPARE(matches.at(2).text, u"old-web"_s);
        QCOMPARE(matches.at(0).id, m_ids.at(0));
        QCOMPARE(matches.at(0).properties.value(u"actions"_s).toStringList(), QStringList{u"start"_s});
        QVERIFY(matches.at(2).properties.value(u"actions"_s).toStringList().isEmpty());
        QVERIFY(matches.at(0).category > matches.at(1).category && matches.at(1).category > matches.at(2).category);

        QVERIFY(runner.Match(u"nothing like it"_s).isEmpty());
        QVERIFY(runner.Match(u"  "_s).isEmpty());
        QVERIFY(runner.Match(QString(Runner::MaxQuery + 1, u'w')).isEmpty());
        QCOMPARE(runner.Match(u"machine"_s).size(), Runner::MaxMatches);
        QCOMPARE(runner.Actions().size(), 1);
        QCOMPARE(runner.Actions().constFirst().id, u"start"_s);
    }

    void opens()
    {
        Runner runner(m_open);
        const QString id = m_ids.at(0);
        runner.SetActivationToken(u"token1"_s);
        runner.Run(id, {});
        QCOMPARE(m_opened, (QStringList{u"token1"_s, u"--show"_s, u"--vm"_s, id}));
        // A token is for one time.
        runner.Run(id, u"start"_s);
        QCOMPARE(m_opened, (QStringList{QString(), u"--start"_s, u"--vm"_s, id}));
        m_opened.clear();
        runner.Run(id, u"stop"_s);
        runner.Run(u"--help"_s, {});
        QVERIFY(m_opened.isEmpty());
    }

    // KRU-3.
    void isQuick()
    {
        Runner runner(m_open);
        qint64 best = std::numeric_limits<qint64>::max();
        for (int i = 0; i < 5; ++i) {
            QElapsedTimer time;
            time.start();
            QCOMPARE(runner.Match(u"machine"_s).size(), Runner::MaxMatches);
            best = std::min(best, time.elapsed());
        }
        qInfo("%lld ms with 50 virtual machines", best);
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
        // They make it several times slower, and other tests run beside it.
        constexpr qint64 Limit = 3000;
#else
        constexpr qint64 Limit = 100;
#endif
        QVERIFY(best < Limit);
    }

    // KRU-2: the types on the bus are those that KRunner reads.
    void onTheBus()
    {
        Runner runner(m_open);
        QDBusConnection bus = QDBusConnection::sessionBus();
        QVERIFY(bus.registerObject(u"/runner"_s, &runner, QDBusConnection::ExportAllSlots));
        QDBusInterface introspection(bus.baseService(), u"/runner"_s, u"org.freedesktop.DBus.Introspectable"_s, bus);
        const QDBusReply<QString> text = introspection.call(u"Introspect"_s);
        QVERIFY(text.isValid());
        for (const QString &part : {u"interface name=\"org.kde.krunner1\""_s, u"type=\"a(sssida{sv})\""_s, u"type=\"a(sss)\""_s}) {
            QVERIFY2(text.value().contains(part), qPrintable(text.value()));
        }
        for (const QString &method : {u"Actions"_s, u"Match"_s, u"Run"_s, u"SetActivationToken"_s, u"Teardown"_s}) {
            QVERIFY2(text.value().contains(u"method name=\"%1\""_s.arg(method)), qPrintable(method));
        }
        QDBusInterface asked(bus.baseService(), u"/runner"_s, u"org.kde.krunner1"_s, bus);
        const QDBusReply<RunnerMatches> matches = asked.call(u"Match"_s, u"web"_s);
        QVERIFY2(matches.isValid(), qPrintable(matches.error().message()));
        QCOMPARE(matches.value().size(), 3);
        QCOMPARE(matches.value().constFirst().properties.value(u"actions"_s).toStringList(), QStringList{u"start"_s});
        bus.unregisterObject(u"/runner"_s);
    }

    // The three places that name the service.
    void filesAgree()
    {
        const QDir data(QStringLiteral(PVM_DATA_DIR));
        QSettings runner(data.filePath(u"plasma-runner-plasmavirtualmachines.desktop"_s), QSettings::IniFormat);
        runner.beginGroup(u"Desktop Entry"_s);
        const QString name = runner.value(u"X-Plasma-DBusRunner-Service"_s).toString();
        QVERIFY(!name.isEmpty());
        QCOMPARE(runner.value(u"X-Plasma-DBusRunner-Path"_s).toString(), u"/runner"_s);
        QFile file(data.filePath(u"io.github.nvaert1986.plasmavirtualmachines.runner.service.in"_s));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray content = file.readAll();
        QVERIFY(content.contains(QByteArray("Name=" + name.toUtf8() + '\n')));
        QVERIFY(content.contains("/plasma-vm internal krunner\n"));
        QCOMPARE(QString(Runner::ServiceName), name);
    }

private:
    QStringList m_ids;
    QStringList m_opened;
    Runner::Open m_open = [this](const QStringList &arguments, const QString &token) {
        m_opened = QStringList{token} + arguments;
        return Status{};
    };
};

int main(int argc, char **argv)
{
    // Nothing of the user's is read or changed. This must happen before Qt looks at it.
    const QTemporaryDir home;
    const QByteArray path = home.path().toLocal8Bit();
    qputenv("HOME", path);
    qputenv("XDG_CONFIG_HOME", QByteArray(path + "/.config"));
    qputenv("XDG_DATA_HOME", QByteArray(path + "/.local/share"));
    qputenv("XDG_STATE_HOME", QByteArray(path + "/.local/state"));
    qputenv("PLASMA_VM_UNIT_PREFIX", QByteArray("plasma-vm-krunnertest" + QByteArray::number(::getpid()) + "-"));
    QCoreApplication application(argc, argv);
    KRunnerTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "krunnertest.moc"
