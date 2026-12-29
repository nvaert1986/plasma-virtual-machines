// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "testsupport.h"

#include "config/vmstore.h"
#include "util/fileio.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::TestSupport;

class VmStoreTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    // CFG-1.
    void createMakesTheFolderLayout()
    {
        QTemporaryDir temp;
        const QString folder = temp.filePath(u"sample"_s);
        QVERIFY(VmStore::create(folder, sampleConfig()).has_value());
        QVERIFY(QFileInfo(folder + u"/vm.json"_s).isFile());
        QVERIFY(QFileInfo(folder + u"/disks"_s).isDir());
        QVERIFY(QFileInfo(folder + u"/logs"_s).isDir());
        const Result<VmConfig> loaded = VmStore::load(folder);
        QVERIFY(loaded.has_value());
        QCOMPARE(*loaded, sampleConfig());
    }

    void createRefusesAnExistingVm()
    {
        QTemporaryDir temp;
        const QString folder = temp.filePath(u"sample"_s);
        QVERIFY(VmStore::create(folder, sampleConfig()).has_value());
        const Status again = VmStore::create(folder, sampleConfig());
        QVERIFY(!again.has_value());
        QCOMPARE(again.error().code, ErrorCode::WrongState);
    }

    void createRefusesAnInvalidConfig()
    {
        QTemporaryDir temp;
        VmConfig config = sampleConfig();
        config.memory.sizeMiB = 0;
        QVERIFY(!VmStore::create(temp.filePath(u"bad"_s), config).has_value());
        QVERIFY(!QFileInfo::exists(temp.filePath(u"bad/vm.json"_s)));
    }

    // CFG-10, CFG-11.
    void saveAdvancesTheRevision()
    {
        QTemporaryDir temp;
        const QString folder = temp.filePath(u"sample"_s);
        VmConfig config = sampleConfig();
        QVERIFY(VmStore::create(folder, config).has_value());
        config.memory.sizeMiB = 4096;
        QVERIFY(VmStore::save(folder, config).has_value());
        QCOMPARE(config.revision, 1);
        const Result<VmConfig> loaded = VmStore::load(folder);
        QCOMPARE(loaded->revision, 1);
        QCOMPARE(loaded->memory.sizeMiB, 4096);
    }

    // CFG-7, CFG-21: reading changes nothing on disk; the first save keeps the old file once.
    void oldFormatIsKeptOnce()
    {
        QTemporaryDir temp;
        const QString folder = temp.filePath(u"old"_s);
        QVERIFY(QDir().mkpath(folder));
        const QByteArray original = toBytes(sampleJsonVersionOne());
        QVERIFY(writeFileAtomic(VmStore::configPath(folder), original).has_value());

        Result<VmConfig> config = VmStore::load(folder);
        QVERIFY(config.has_value());
        QCOMPARE(*readFileLimited(VmStore::configPath(folder), MaxConfigBytes), original);

        QVERIFY(VmStore::save(folder, *config).has_value());
        const QString backup = VmStore::configPath(folder) + u".v1.bak"_s;
        QCOMPARE(*readFileLimited(backup, MaxConfigBytes), original);
        QCOMPARE(*VmConfig::storedFormatVersion(*readFileLimited(VmStore::configPath(folder), MaxConfigBytes)), CurrentFormatVersion);

        QVERIFY(VmStore::save(folder, *config).has_value());
        QCOMPARE(*readFileLimited(backup, MaxConfigBytes), original);
    }

    void staleWriterIsRefused()
    {
        QTemporaryDir temp;
        const QString folder = temp.filePath(u"sample"_s);
        VmConfig first = sampleConfig();
        QVERIFY(VmStore::create(folder, first).has_value());
        VmConfig second = first;

        first.memory.sizeMiB = 4096;
        QVERIFY(VmStore::save(folder, first).has_value());

        second.cpu.cores = 4;
        const Status stale = VmStore::save(folder, second);
        QVERIFY(!stale.has_value());
        QCOMPARE(stale.error().code, ErrorCode::WrongState);
        // The newer change survived untouched.
        QCOMPARE(VmStore::load(folder)->memory.sizeMiB, 4096);
        QCOMPARE(VmStore::load(folder)->cpu.cores, 2);
    }

    void saveRefusesAForeignFolder()
    {
        QTemporaryDir temp;
        const QString folder = temp.filePath(u"sample"_s);
        QVERIFY(VmStore::create(folder, sampleConfig()).has_value());
        VmConfig other = sampleConfig();
        other.uuid = QUuid::createUuid();
        QVERIFY(!VmStore::save(folder, other).has_value());
    }

    void savePreservesPermissions()
    {
        QTemporaryDir temp;
        const QString folder = temp.filePath(u"sample"_s);
        VmConfig config = sampleConfig();
        QVERIFY(VmStore::create(folder, config).has_value());
        const QString path = VmStore::configPath(folder);
        const QFileDevice::Permissions restricted = QFileDevice::ReadOwner | QFileDevice::WriteOwner;
        QVERIFY(QFile::setPermissions(path, restricted));
        config.description = u"changed"_s;
        QVERIFY(VmStore::save(folder, config).has_value());
        QCOMPARE(QFile::permissions(path) & (QFileDevice::ReadGroup | QFileDevice::ReadOther | QFileDevice::WriteGroup | QFileDevice::WriteOther),
                 QFileDevice::Permissions());
    }

    // What is saved must stay readable: the reader refuses files above this size.
    void saveRefusesAnOversizedConfiguration()
    {
        QTemporaryDir temp;
        const QString folder = temp.filePath(u"sample"_s);
        VmConfig config = sampleConfig();
        QVERIFY(VmStore::create(folder, config).has_value());
        const Result<QByteArray> before = readFileLimited(VmStore::configPath(folder), MaxConfigBytes);
        QVERIFY(before.has_value());

        // Every single value is within its own limit; together they are not.
        for (int i = 0; i < Limits::MaxExtraArgs; ++i) {
            config.extraArgs.append(QString(4096, u'\u20ac'));
        }
        QVERIFY(config.check().has_value());
        const int revision = static_cast<int>(config.revision);
        const Status saved = VmStore::save(folder, config);
        QVERIFY(!saved.has_value());
        QCOMPARE(saved.error().code, ErrorCode::InvalidConfig);
        QCOMPARE(static_cast<int>(config.revision), revision);
        // The file on disk is untouched.
        QCOMPARE(readFileLimited(VmStore::configPath(folder), MaxConfigBytes).value_or(QByteArray()), *before);
    }

    void lockExcludesASecondHolder()
    {
        QTemporaryDir temp;
        const Result<FolderLock> first = FolderLock::acquire(temp.path(), 100);
        QVERIFY(first.has_value());
        // The same process can test this because the lock is per lock object.
        const Result<FolderLock> second = FolderLock::acquire(temp.path(), 100);
        QVERIFY(!second.has_value());
        QCOMPARE(second.error().code, ErrorCode::WrongState);
    }

    void loadReportsAMissingFile()
    {
        QTemporaryDir temp;
        const Result<VmConfig> loaded = VmStore::load(temp.path());
        QVERIFY(!loaded.has_value());
        QCOMPARE(loaded.error().code, ErrorCode::NotFound);
    }

    // CFG-12.
    void pathHandling()
    {
        const QString folder = u"/vms/sample"_s;
        QCOMPARE(VmStore::resolvePath(folder, u"disks/a.qcow2"_s), u"/vms/sample/disks/a.qcow2"_s);
        QCOMPARE(VmStore::resolvePath(folder, u"/images/b.raw"_s), u"/images/b.raw"_s);
        // Not one of Qt's own paths.
        QCOMPARE(VmStore::resolvePath(folder, u":b.raw"_s), u"/vms/sample/:b.raw"_s);
        QCOMPARE(VmStore::storablePath(folder, u"/vms/sample/disks/a.qcow2"_s), u"disks/a.qcow2"_s);
        QCOMPARE(VmStore::storablePath(folder, u"/images/b.raw"_s), u"/images/b.raw"_s);
        // A sibling folder with a longer name is not "inside".
        QVERIFY(!VmStore::isInsideFolder(folder, u"/vms/sample2/disks/a.qcow2"_s));
        QVERIFY(VmStore::isInsideFolder(folder, u"/vms/sample/x/../disks/a.qcow2"_s));
        QVERIFY(!VmStore::isInsideFolder(folder, u"/vms/sample/../other/a.qcow2"_s));
    }

    void symlinkedDisksFolderIsNotDeletable()
    {
        QTemporaryDir temp;
        const QString folder = temp.filePath(u"vm"_s);
        QVERIFY(QDir().mkpath(folder + u"/disks"_s));
        QVERIFY(QDir().mkpath(temp.filePath(u"elsewhere"_s)));
        QVERIFY(QFile::link(temp.filePath(u"elsewhere"_s), folder + u"/linked"_s));
        QVERIFY(VmStore::mayDelete(folder, folder + u"/disks/a.qcow2"_s));
        QVERIFY(!VmStore::mayDelete(folder, folder + u"/linked/a.qcow2"_s));
        QVERIFY(!VmStore::mayDelete(folder, temp.filePath(u"elsewhere/a.qcow2"_s)));
    }

    void readLimit()
    {
        QTemporaryDir temp;
        const QString path = temp.filePath(u"big"_s);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QByteArray(2000, 'x'));
        file.close();
        QVERIFY(readFileLimited(path, 2000).has_value());
        const Result<QByteArray> tooBig = readFileLimited(path, 1999);
        QVERIFY(!tooBig.has_value());
        QCOMPARE(tooBig.error().code, ErrorCode::InvalidConfig);
    }
};

QTEST_GUILESS_MAIN(VmStoreTest)

#include "vmstoretest.moc"
