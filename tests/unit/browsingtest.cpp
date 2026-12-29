// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "browse/browsing.h"
#include "browse/udisks.h"
#include "host/hostsetup.h"
#include "testsupport.h"
#include "util/fileio.h"
#include "util/paths.h"
#include "util/process.h"

#include <QDBusConnection>
#include <QDir>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTest>

using namespace PlasmaVm;
using namespace Qt::StringLiterals;

/// What is decided before UDisks and QEMU are there. The rest is tested in a guest, with the real ones (TST-46).
class BrowsingTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_dir;

    void makeImage(const QStringList &arguments) const
    {
        const Result<ProcessOutput> made = runProcess(Paths::qemuImgBinary(), QStringList{u"create"_s, u"-q"_s} + arguments);
        QVERIFY(made);
        QCOMPARE(made->exitCode, 0);
    }

    [[nodiscard]] KnownVm vmWith(const QString &file) const
    {
        VmConfig config = TestSupport::sampleConfig();
        config.name = u"The Example"_s;
        config.disks.resize(1);
        config.disks.first().id = u"disk1"_s;
        config.disks.first().file = file;
        config.disks.first().format = DiskFormat::Qcow2;
        return KnownVm{.folder = m_dir.path(), .config = config, .error = {}};
    }

private Q_SLOTS:
    void init()
    {
        QVERIFY(m_dir.isValid());
        qputenv("XDG_STATE_HOME", m_dir.filePath(u"state"_s).toUtf8());
    }

    // BRW-26: an address only names what was chosen, and an answer counts for that image alone.
    void chooseAndAgree()
    {
        const QString image = m_dir.filePath(u"one.qcow2"_s);
        makeImage({u"-f"_s, u"qcow2"_s, image, u"1M"_s});
        const Result<Browsing::Choice> chosen = Browsing::choose(image, {}, u"My \"Disk\" / 1"_s, {});
        QVERIFY2(chosen.has_value(), qPrintable(chosen ? QString() : chosen.error().fullText()));
        QVERIFY2(QRegularExpression(u"\\Amy-disk-1-[0-9a-f]{8}\\z"_s).match(chosen->id).hasMatch(), qPrintable(chosen->id));
        QCOMPARE(chosen->format, u"qcow2"_s);
        QCOMPARE(chosen->title, u"My \"Disk\" / 1"_s);
        QVERIFY(!chosen->agreed);
        QVERIFY(Browsing::warning(*chosen).contains(chosen->title));
        QCOMPARE(Browsing::address(*chosen), u"vmfiles:/%1/"_s.arg(chosen->id));

        const Result<QList<Browsing::View>> early = Browsing::open(chosen->id, {});
        QVERIFY(!early && early.error().code == ErrorCode::WrongState);
        QVERIFY(Browsing::agree(chosen->id));
        QVERIFY(Browsing::find(chosen->id)->agreed);
        QVERIFY(Browsing::choose(image, {}, u"My \"Disk\" / 1"_s, {})->agreed);
        // A snapshot is something else to look at.
        const Result<Browsing::Choice> before = Browsing::choose(image, u"pvm-12345678"_s, u"My \"Disk\" / 1"_s, {});
        QVERIFY(before && before->id != chosen->id && !before->agreed);

        for (const QString &wrong : {u"other"_s, QString(), u".."_s, u"a/b"_s, u"../one"_s, u"UPPER"_s, u"a--b"_s, u"-a"_s, QString(61, u'a')}) {
            QVERIFY2(!Browsing::find(wrong), qPrintable(wrong));
            QVERIFY(!Browsing::agree(wrong));
        }
    }

    // Names without a letter that fits, and long ones.
    void strangeTitles()
    {
        const QString image = m_dir.filePath(u"two.qcow2"_s);
        makeImage({u"-f"_s, u"qcow2"_s, image, u"1M"_s});
        for (const QString &title : QStringList{u"---"_s, u"\u65e5\u672c"_s, QString(300, u'x'), u"a - b -"_s, QString(39, u'x') + u"- y"_s}) {
            const Result<Browsing::Choice> chosen = Browsing::choose(image, {}, title, {});
            QVERIFY(chosen.has_value());
            const Result<Browsing::Choice> found = Browsing::find(chosen->id);
            QVERIFY2(found && *found == *chosen, qPrintable(chosen->id));
        }
    }

    void damagedChoice_data()
    {
        QTest::addColumn<QByteArray>("data");
        QTest::newRow("nothing") << QByteArray();
        QTest::newRow("no object") << QByteArray("[]");
        QTest::newRow("relative") << QByteArray(R"({"title":"a","image":"b","format":"raw","snapshot":"","agreed":true})");
        QTest::newRow("no format") << QByteArray(R"({"title":"a","image":"/b","format":"","snapshot":"","agreed":true})");
        QTest::newRow("wrong kind") << QByteArray(R"({"title":"a","image":"/b","format":"raw","snapshot":"","agreed":"yes"})");
        QTest::newRow("more") << QByteArray(R"({"title":"a","image":"/b","format":"raw","snapshot":"","agreed":true,"other":1})");
    }
    void damagedChoice()
    {
        QFETCH(QByteArray, data);
        QVERIFY(!Browsing::fromJson(data, u"a-1"_s));
    }

    // BRW-17: an image from elsewhere does not get another file read.
    void foreignBase()
    {
        const QString base = m_dir.filePath(u"base.qcow2"_s);
        const QString image = m_dir.filePath(u"on-it.qcow2"_s);
        makeImage({u"-f"_s, u"qcow2"_s, base, u"1M"_s});
        makeImage({u"-f"_s, u"qcow2"_s, u"-F"_s, u"qcow2"_s, u"-b"_s, base, image});
        const Result<Browsing::Choice> refused = Browsing::choose(image, {}, u"x"_s, {});
        QVERIFY(!refused && refused.error().details.join(u' ').contains(base));
        // One of a VM here is known, and so is what it builds on.
        const KnownVm vm = vmWith(image);
        const Result<Browsing::Choice> own = Browsing::chooseDisk(vm, u"disk1"_s, {}, {vm});
        QVERIFY2(own.has_value(), qPrintable(own ? QString() : own.error().fullText()));
        QCOMPARE(own->title, u"The Example disk1"_s);
        QVERIFY(!Browsing::chooseDisk(vm, u"disk2"_s, {}, {vm}));
        QVERIFY(!Browsing::chooseDisk(vm, u"disk1"_s, u"12345678"_s, {vm}));
        QVERIFY(QFile::remove(base));
        QVERIFY(!Browsing::chooseDisk(vm, u"disk1"_s, {}, {vm}));
    }

    void physicalDisk()
    {
        KnownVm vm = vmWith(u"/dev/disk/by-id/example"_s);
        vm.config->disks.first().physical = PhysicalDiskIdentity{};
        QVERIFY(!Browsing::chooseDisk(vm, u"disk1"_s, {}, {vm}));
    }

    // Nothing is open, so nothing stands in the way.
    void nothingIsOpen()
    {
        const KnownVm vm = vmWith(u"/x.qcow2"_s);
        QVERIFY(Browsing::active().isEmpty());
        QVERIFY(Browsing::makeRoom(vm));
        QVERIFY(Browsing::endFor(vm));
        QVERIFY(!Browsing::reach(u"other-1"_s, 1));
        QCOMPARE(Browsing::reach(u"other-1"_s, 1).error().code, ErrorCode::WrongState);
    }

    // BRW-25.
    void sharedFuse_data()
    {
        QTest::addColumn<QByteArray>("rules");
        QTest::addColumn<bool>("shared");
        QTest::newRow("empty") << QByteArray() << false;
        QTest::newRow("comment") << QByteArray("# user_allow_other\n") << false;
        QTest::newRow("on") << QByteArray("mount_max = 1000\n user_allow_other \n") << true;
        QTest::newRow("last line") << QByteArray("user_allow_other") << true;
        QTest::newRow("other word") << QByteArray("user_allow_others\n") << false;
    }
    void sharedFuse()
    {
        QFETCH(QByteArray, rules);
        QFETCH(bool, shared);
        QTemporaryDir root;
        QVERIFY(QDir(root.path()).mkpath(u"etc"_s));
        QVERIFY(writeFileAtomic(root.filePath(u"etc/fuse.conf"_s), rules));
        qputenv("PLASMA_VM_HOST_ROOT", root.path().toUtf8());
        const auto forget = qScopeGuard([] {
            qunsetenv("PLASMA_VM_HOST_ROOT");
        });
        QCOMPARE(HostSetup::isFuseShared(), shared);
    }

    // Without UDisks, what is given back counts as done or says why not, and nothing hangs.
    void noUdisks()
    {
        qputenv("PLASMA_VM_UDISKS_BUS", QByteArray("unix:path=" + m_dir.filePath(u"no-bus"_s).toUtf8()));
        const auto forget = qScopeGuard([] {
            qunsetenv("PLASMA_VM_UDISKS_BUS");
            QDBusConnection::disconnectFromBus(u"plasma-vm-udisks"_s);
        });
        const Result<QString> loop = Udisks::setUpLoop(0, 0, 512);
        QVERIFY(!loop && loop.error().code == ErrorCode::Preflight);
        QVERIFY(!Udisks::mount(u"/org/freedesktop/UDisks2/block_devices/loop0"_s));
        QVERIFY(!Udisks::isTwin(u"/org/freedesktop/UDisks2/block_devices/loop0"_s));
    }

    // The part with rights refuses whatever it does not know, and does nothing without them.
    void setupProgram()
    {
        for (const QStringList &arguments : {QStringList{u"share-fuse"_s}, QStringList{u"share-fuse"_s, u"/etc/x"_s}, QStringList{u"share"_s}}) {
            QCOMPARE_NE(QProcess::execute(QStringLiteral(PVM_SETUP_BINARY), arguments), 0);
        }
    }
};

QTEST_GUILESS_MAIN(BrowsingTest)

#include "browsingtest.moc"
