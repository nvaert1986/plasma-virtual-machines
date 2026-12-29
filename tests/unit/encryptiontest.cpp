// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Encrypted disks without a guest (STO-11 to STO-16): the way of the password, the question for it, KWallet,
// and what is done with such images. All images are small, and made here.

#include "config/vmstore.h"
#include "inventedwallet.h"
#include "manage/encrypteddisks.h"
#include "manage/vmcopy.h"
#include "manage/vmexport.h"
#include "manage/vmmanager.h"
#include "qemu/qemuimg.h"
#include "snapshot/snapshots.h"
#include "storage/diskimport.h"
#include "storage/diskkey.h"
#include "storage/wallet.h"
#include "util/fileio.h"
#include "util/paths.h"
#include "util/process.h"
#include "util/secretfile.h"

#include <QFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include <thread>
#include <unistd.h>

using namespace PlasmaVm;
using namespace Qt::StringLiterals;

namespace
{

const QString First = u"correct horse 7"_s;
const QString Second = u"b\u00e4ttery staple, 8"_s;

} // namespace

class EncryptionTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_home;

    static KnownVm known(const QString &folder)
    {
        KnownVm vm;
        vm.folder = folder;
        if (const Result<VmConfig> config = VmStore::load(folder)) {
            vm.config = *config;
        }
        return vm;
    }

    /// A VM with an encrypted copy of @p data.
    Result<QString> make(const QString &name, const QByteArray &data) const
    {
        const QString source = m_home.filePath(name + u".raw"_s);
        (void)writeFileAtomic(source, data);
        VmManager::CreateRequest wanted;
        wanted.options.name = name;
        wanted.options.memoryMiB = 256;
        wanted.location = m_home.filePath(u"VM"_s);
        VmManager::DiskSource disk;
        disk.kind = VmManager::DiskSource::Kind::Import;
        disk.file = source;
        disk.format = u"raw"_s;
        disk.encrypt = true;
        wanted.disk = disk;
        const DiskKey::Scope key(First);
        return VmManager::create(wanted);
    }

    static QByteArray someData()
    {
        QByteArray data;
        for (int i = 0; i < 65536; ++i) {
            data += QByteArray::number(i) + ' ';
        }
        data.resize(2 * 1024 * 1024);
        return data;
    }

    /// What the guest sees on the first disk, or why not.
    QByteArray contentOf(const QString &folder, const QString &password) const
    {
        const VmConfig config = VmStore::load(folder).value();
        const QString raw = m_home.filePath(u"content.raw"_s);
        QFile::remove(raw);
        const DiskKey::Scope key(password);
        const Result<QemuImg::ImageArguments> image =
            QemuImg::argumentsFor(VmStore::resolvePath(folder, config.disks.at(0).file), QemuImg::formatOf(config.disks.at(0)));
        if (!image) {
            return image.error().fullText().toUtf8();
        }
        const Result<ProcessOutput> done = runProcess(Paths::qemuImgBinary(),
                                                      QStringList{u"convert"_s} + image->options + QStringList{u"-O"_s, u"raw"_s, image->image, raw},
                                                      60000,
                                                      1024LL * 1024,
                                                      image->descriptors());
        QFile file(raw);
        return done && done->exitCode == 0 && file.open(QIODevice::ReadOnly) ? file.readAll() : done ? done->standardError : QByteArray("no qemu-img");
    }

    static QString text(const Status &status)
    {
        return status ? QString() : status.error().fullText();
    }

private Q_SLOTS:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(false);
        qputenv("XDG_CONFIG_HOME", m_home.filePath(u"config"_s).toUtf8());
        qputenv("XDG_CACHE_HOME", m_home.filePath(u"cache"_s).toUtf8());
        qputenv("PLASMA_VM_UNIT_PREFIX", "plasma-vm-encryptiontest-");
        qputenv("PLASMA_VM_WALLET_BUS", "unix:path=/nonexistent");
        if (Paths::qemuImgBinary().isEmpty()) {
            QSKIP("qemu-img is not installed");
        }
    }

    void cleanup()
    {
        DiskKey::setAsker({});
        DiskKey::forget();
    }

    // STO-12: read once, and never through a file.
    void secretFile()
    {
        const Result<std::shared_ptr<SecretFile>> secret = SecretFile::create("top secret");
        QVERIFY(secret.has_value());
        char buffer[64];
        QCOMPARE(::read((*secret)->descriptor(), buffer, sizeof buffer), 10);
        QCOMPARE(QByteArray(buffer, 10), QByteArray("top secret"));
        QCOMPARE(::read((*secret)->descriptor(), buffer, sizeof buffer), 0);
        QVERIFY(!SecretFile::create(QByteArray(SecretFile::MaxBytes + 1, 'x')));
        // Another program gets it only when it is handed over.
        const Result<std::shared_ptr<SecretFile>> kept = SecretFile::create("top secret");
        const Result<ProcessOutput> without = runProcess(u"cat"_s, {(*kept)->path()});
        QVERIFY(!without || without->exitCode != 0);
        const Result<ProcessOutput> with = runProcess(u"cat"_s, {(*kept)->path()}, 10000, 1024, {(*kept)->descriptor()});
        QVERIFY(with.has_value());
        QCOMPARE(with->standardOutput, QByteArray("top secret"));
    }

    void keyOfAThread()
    {
        QVERIFY(!DiskKey::checkNew(u"seven77"_s));
        QVERIFY(DiskKey::checkNew(u"eight888"_s));
        QVERIFY(DiskKey::checkNew(QString(DiskKey::MaxCharacters, u'x')));
        QVERIFY(!DiskKey::checkNew(QString(DiskKey::MaxCharacters + 1, u'x')));
        QVERIFY(!DiskKey::current());
        QCOMPARE(DiskKey::needed().error().code, ErrorCode::Password);
        {
            const DiskKey::Scope outer(First);
            QCOMPARE(DiskKey::current().value(), First.toUtf8());
            {
                const DiskKey::Scope inner(Second);
                QCOMPARE(DiskKey::current().value(), Second.toUtf8());
                const DiskKey::Scope nothing{QString()};
                QCOMPARE(DiskKey::current().value(), Second.toUtf8());
            }
            QCOMPARE(DiskKey::current().value(), First.toUtf8());
            bool elsewhere = true;
            std::thread([&elsewhere] {
                elsewhere = DiskKey::current().has_value();
            }).join();
            QVERIFY(!elsewhere);
        }
        QVERIFY(!DiskKey::current());
        const QUuid vm = QUuid::createUuid();
        DiskKey::keep(vm, First);
        QVERIFY(DiskKey::isKept());
        DiskKey::forgetOthers(vm);
        QVERIFY(DiskKey::current().has_value());
        // Never for the disks of another VM.
        DiskKey::forgetOthers(QUuid::createUuid());
        QVERIFY(!DiskKey::current());
    }

    // STO-11, STO-12: asked for when needed, again when wrong, and only then remembered.
    void question()
    {
        const Result<QString> folder = make(u"question"_s, someData());
        QVERIFY2(folder.has_value(), qPrintable(folder ? QString() : folder.error().fullText()));
        const VmConfig config = VmStore::load(*folder).value();
        QVERIFY(config.disks.at(0).encrypted);
        QCOMPARE(EncryptedDisks::check(*folder, config).error().code, ErrorCode::Password);
        QStringList answers{u"not the password"_s, u"nor is this one"_s, First};
        QList<bool> again;
        int accepted = 0;
        DiskKey::setAsker([&](const DiskKey::Question &asked) -> Result<DiskKey::Answer> {
            again.append(asked.again);
            if (asked.vm != config.uuid || asked.name != u"question"_s || answers.isEmpty()) {
                return fail(ErrorCode::Cancelled, u"cancelled"_s);
            }
            return DiskKey::Answer{answers.takeFirst(), [&accepted] {
                                       ++accepted;
                                   }};
        });
        QCOMPARE(text(EncryptedDisks::check(*folder, config)), QString());
        QCOMPARE(again, (QList<bool>{false, true, true}));
        QCOMPARE(accepted, 1);
        // Not asked twice for one VM.
        QVERIFY(EncryptedDisks::check(*folder, config));
        QCOMPARE(again.size(), 3);
        DiskKey::forget();
        QCOMPARE(EncryptedDisks::check(*folder, config).error().code, ErrorCode::Cancelled);
        // A password that somebody gave with the operation is not asked for again.
        const DiskKey::Scope wrong(Second);
        QCOMPARE(EncryptedDisks::check(*folder, config).error().code, ErrorCode::Password);
        QCOMPARE(again.size(), 4);
    }

    // STO-11: nothing of the content or of the image format can be seen, and copies are as good as the original.
    void content()
    {
        const QByteArray data = someData();
        const Result<QString> folder = make(u"content"_s, data);
        QVERIFY(folder.has_value());
        const QString image = VmStore::resolvePath(*folder, VmStore::load(*folder)->disks.at(0).file);
        QFile file(image);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        QVERIFY(bytes.startsWith("LUKS"));
        QVERIFY(!bytes.contains("QFI\xfb") && !bytes.contains(data.first(64)));
        QVERIFY(QemuImg::isLuks(Paths::qemuImgBinary(), image));
        QVERIFY(!QemuImg::isLuks(Paths::qemuImgBinary(), m_home.filePath(u"content.raw"_s)));
        QVERIFY(contentOf(*folder, First) == data);
        QVERIFY(contentOf(*folder, Second).contains("Invalid password"));

        // A second disk gets the same password or none at all.
        VmConfig config = VmStore::load(*folder).value();
        VmManager::DiskSource more;
        more.sizeBytes = 8LL * 1024 * 1024;
        more.encrypt = true;
        {
            const DiskKey::Scope other(Second);
            QCOMPARE(VmManager::addDisk(config, *folder, more, DiskBus::VirtioScsi, false, {}).error().code, ErrorCode::Password);
        }
        const DiskKey::Scope key(First);
        const Result<VmManager::AddedDisk> added = VmManager::addDisk(config, *folder, more, DiskBus::VirtioScsi, false, {});
        QVERIFY2(added.has_value(), qPrintable(added ? QString() : added.error().fullText()));
        QVERIFY(config.disks.at(1).encrypted);
        QCOMPARE(text(VmStore::save(*folder, config)), QString());

        // STO-16.
        const KnownVm vm = known(*folder);
        QCOMPARE(VmManager::diskSize(vm, config.disks.at(1)).value_or(0), more.sizeBytes);
        QVERIFY(VmManager::growDisk(vm, config.disks.at(1), 2 * more.sizeBytes).has_value());
        QCOMPARE(VmManager::diskSize(vm, config.disks.at(1)).value_or(0), 2 * more.sizeBytes);
    }

    // STO-15: also the images of snapshots, with the old password gone from every one.
    void changePassword()
    {
        const QByteArray data = someData();
        const Result<QString> folder = make(u"change"_s, data);
        QVERIFY(folder.has_value());
        QCOMPARE(EncryptedDisks::changePassword(known(*folder), Second).error().code, ErrorCode::Password);
        {
            const DiskKey::Scope wrong(Second);
            QCOMPARE(EncryptedDisks::changePassword(known(*folder), First).error().code, ErrorCode::Password);
        }
        const DiskKey::Scope key(First);
        QVERIFY(!EncryptedDisks::changePassword(known(*folder), u"short"_s));
        QVERIFY(!EncryptedDisks::changePassword(known(*folder), First));
        QCOMPARE(EncryptedDisks::changePassword(known(*folder), Second).value_or(QStringList{u"failed"_s}), QStringList());
        QVERIFY(contentOf(*folder, First).contains("Invalid password"));
        QVERIFY(contentOf(*folder, Second) == data);
    }

    // STO-15: after an interruption the old password still opens an image, until the new one is set again.
    void interruptedChange()
    {
        const QString program = Paths::qemuImgBinary();
        const Result<QString> folder = make(u"interrupted"_s, someData());
        QVERIFY(folder.has_value());
        const QString image = VmStore::resolvePath(*folder, known(*folder).validConfig().disks.at(0).file);
        QCOMPARE(text(QemuImg::addPassword(program, image, First.toUtf8(), Second.toUtf8(), 3)), QString());
        VmConfig old = known(*folder).validConfig();
        const DiskKey::Scope key(Second);
        QCOMPARE(EncryptedDisks::changePassword(known(*folder), Second).value_or(QStringList{u"failed"_s}), QStringList());
        QCOMPARE(QemuImg::passwordPlaces(program, image).value().used.size(), 1);
        // Whoever read the settings before cannot save a disk with the old password.
        QCOMPARE(VmStore::save(*folder, old).error().code, ErrorCode::WrongState);
        QVERIFY(contentOf(*folder, First).contains("Invalid password"));
        QVERIFY(!EncryptedDisks::changePassword(known(*folder), Second));

        // An image that another VM uses would lock that one out.
        VmConfig config = known(*folder).validConfig();
        config.uuid = QUuid::createUuid();
        config.name = u"second-user"_s;
        config.disks[0].file = image;
        const QString other = m_home.filePath(u"VM/second-user"_s);
        QVERIFY(QDir().mkpath(other));
        QCOMPARE(text(writeFileAtomic(VmStore::configPath(other), config.toJson())), QString());
        QCOMPARE(EncryptedDisks::changePassword(known(*folder), First).error().code, ErrorCode::WrongState);
        QVERIFY(contentOf(*folder, Second).size() > 1024);
        QVERIFY(QDir(other).removeRecursively());
    }

    // STO-14: one password for all disks of a VM, also for an image that was made elsewhere.
    void foreignImage()
    {
        const Result<QString> folder = make(u"own"_s, someData());
        QVERIFY(folder.has_value());
        const QString image = m_home.filePath(u"foreign.qcow2"_s);
        {
            const DiskKey::Scope key(Second);
            QCOMPARE(text(QemuImg::createEncrypted(Paths::qemuImgBinary(), image, 1024LL * 1024)), QString());
        }
        VmManager::DiskSource source;
        source.kind = VmManager::DiskSource::Kind::UseInPlace;
        source.file = image;
        QStringList wallet;
        DiskKey::setAsker([&wallet](const DiskKey::Question &) {
            return DiskKey::Answer{First, [&wallet] {
                                       wallet.append(First);
                                   }};
        });
        VmConfig config = known(*folder).validConfig();
        const Result<VmManager::AddedDisk> refused = VmManager::addDisk(config, *folder, source, DiskBus::VirtioBlk, false);
        QVERIFY(!refused.has_value());
        QVERIFY2(refused.error().message.contains(u"another password"_s), qPrintable(refused.error().fullText()));
        QVERIFY(wallet.isEmpty());
        QCOMPARE(config.disks.size(), 1);
        // The same when it is in the settings already.
        DiskConfig disk = config.disks.at(0);
        disk.id = u"disk1"_s;
        disk.file = image;
        config.disks.append(disk);
        QCOMPARE(EncryptedDisks::check(*folder, config).error().code, ErrorCode::WrongState);
        QVERIFY(wallet.isEmpty());
        config.disks.removeLast();
        QCOMPARE(text(EncryptedDisks::check(*folder, config)), QString());
        QCOMPARE(wallet, QStringList{First});
    }

    // STO-15: a container has room for eight passwords, and every room can be used again and again.
    void manyPasswords()
    {
        const QString program = Paths::qemuImgBinary();
        const QString image = m_home.filePath(u"many.qcow2"_s);
        QByteArray present = "password number 0";
        {
            const DiskKey::Scope key(QString::fromUtf8(present));
            QCOMPARE(text(QemuImg::createEncrypted(program, image, 1024LL * 1024)), QString());
        }
        for (int i = 1; i < 9; ++i) {
            const QByteArray next = "password number " + QByteArray::number(i);
            const Result<QemuImg::PasswordPlaces> places = QemuImg::passwordPlaces(program, image);
            QVERIFY(places.has_value());
            QCOMPARE(places->used.size(), 1);
            QCOMPARE(places->unused.size(), 7);
            // The last place, so that all eight are used in the end.
            const int place = i < 8 ? i : 0;
            QCOMPARE(text(QemuImg::addPassword(program, image, present, next, place)), QString());
            QCOMPARE(text(QemuImg::removePassword(program, image, next, places->used.constFirst())), QString());
            present = next;
        }
        // Without this the content would be lost for ever.
        QVERIFY(!QemuImg::removePassword(program, image, present, 0));
        const DiskKey::Scope key(QString::fromUtf8(present));
        QVERIFY(QemuImg::info(program, image, QString(QemuImg::EncryptedFormat)).has_value());
    }

    // STO-16, STO-17.
    void copies()
    {
        const QByteArray data = someData();
        const Result<QString> folder = make(u"original"_s, data);
        QVERIFY(folder.has_value());
        const DiskKey::Scope key(First);
        VmCopy::CloneRequest wanted;
        wanted.name = u"copy"_s;
        wanted.location = m_home.filePath(u"VM"_s);
        wanted.linked = true;
        QVERIFY(!VmCopy::clone(known(*folder), wanted, {}));
        wanted.linked = false;
        const Result<QString> copy = VmCopy::clone(known(*folder), wanted, {});
        QVERIFY2(copy.has_value(), qPrintable(copy ? QString() : copy.error().fullText()));
        QVERIFY(VmStore::load(*copy)->disks.at(0).encrypted);
        QVERIFY(contentOf(*copy, First) == data);
        // The clone has a key of its own.
        QFile one(VmStore::resolvePath(*folder, VmStore::load(*folder)->disks.at(0).file));
        QFile two(VmStore::resolvePath(*copy, VmStore::load(*copy)->disks.at(0).file));
        QVERIFY(one.open(QIODevice::ReadOnly) && two.open(QIODevice::ReadOnly));
        QVERIFY(one.readAll().last(65536) != two.readAll().last(65536));
    }

    // STO-13, TST-40.
    void wallet()
    {
        const QUuid vm = QUuid::createUuid();
        QVERIFY(!Wallet::isAvailable());
        QVERIFY(!Wallet::has(vm) && !Wallet::read(vm) && !Wallet::write(vm, First));
        TestSupport::InventedWallet invented;
        QVERIFY(invented.works);
        QVERIFY(Wallet::isAvailable());
        QVERIFY(!Wallet::has(vm));
        // Looking does not open the wallet, which could ask the user for a password.
        QVERIFY(!Wallet::read(vm));
        Wallet::remove(vm);
        QCOMPARE(invented.wallet.openings, 0);
        QCOMPARE(text(Wallet::write(vm, First)), QString());
        QVERIFY(Wallet::has(vm));
        QCOMPARE(Wallet::read(vm).value_or(QString()), First);
        QCOMPARE(invented.passwords().size(), 1);
        invented.wallet.opens = false;
        QVERIFY(!Wallet::read(vm) && !Wallet::write(vm, Second));
        invented.wallet.opens = true;
        Wallet::remove(vm);
        QVERIFY(!Wallet::has(vm));
        QVERIFY(invented.passwords().isEmpty());
        invented.wallet.enabled = false;
        QVERIFY(!Wallet::isAvailable() && !Wallet::write(vm, First));
    }
};

QTEST_GUILESS_MAIN(EncryptionTest)

#include "encryptiontest.moc"
