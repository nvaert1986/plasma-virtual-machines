// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// The ways out of a VM that are only there when the user asks for them: SPICE, vsock, shared memory and a
// smartcard reader (SPC-1 to SPC-3, VSK-1, SHM-1, CRD-1).

#include "testsupport.h"

#include "config/allocator.h"
#include "config/vmstore.h"
#include "host/hostcheck.h"
#include "lifecycle/memoryblocks.h"
#include "lifecycle/otherviewer.h"
#include "lifecycle/vmcontrol.h"
#include "qemu/commandline.h"
#include "registry/localaccess.h"
#include "util/paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <sys/stat.h>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::TestSupport;

class LinksTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_home.isValid());
        for (const auto &[name, folder] : {std::pair{"XDG_RUNTIME_DIR", u"run"_s}, {"XDG_CONFIG_HOME", u"config"_s}, {"XDG_DATA_HOME", u"data"_s}}) {
            QVERIFY(QDir().mkpath(m_home.filePath(folder)));
            qputenv(name, m_home.filePath(folder).toUtf8());
        }
        QFile::setPermissions(m_home.filePath(u"run"_s), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        qputenv("PLASMA_VM_MEMORY_BLOCK_DIR", m_home.filePath(u"blocks"_s).toUtf8());
    }

    void settings()
    {
        const QJsonObject document = sampleJson();
        VmConfig config = sampleConfig();
        // A document of an earlier build of this version does not have them.
        QCOMPARE(VmConfig::fromJson(toBytes(withoutLinks(document))).value(), config);
        QVERIFY(!VmConfig::fromJson(toBytes(withValue(document, u"formatVersion"_s, 14))).has_value());

        config.spiceScreen = true;
        QVERIFY(Allocator::setVsock(config, 7).has_value());
        QVERIFY(Allocator::setMemoryBlock(config, u"lab"_s, 64).has_value());
        QVERIFY(Allocator::setSmartcard(config, {CardSource::Certificates, u"/invented/cards"_s, {u"id-cert"_s, u"sign 1"_s, u"enc.2"_s}}).has_value());
        QVERIFY(config.smartcard.pci.has_value());
        QVERIFY2(config.check().has_value(), qPrintable(issueTexts(config.validate()).join(u'\n')));
        QCOMPARE(VmConfig::fromJson(config.toJson()).value(), config);

        const auto check = [&config](const QString &path, const auto &change) {
            VmConfig wrong = config;
            change(wrong);
            const QString texts = issueTexts(wrong.validate()).join(u'\n');
            QVERIFY2(texts.contains(path), qPrintable(path + u": "_s + texts));
        };
        for (const qint64 number : {1LL, 2LL, 0xffffffffLL, -1LL}) {
            check(u"$.vsock.number"_s, [number](VmConfig &c) {
                c.vsock.number = number;
            });
        }
        check(u"$.vsock"_s, [](VmConfig &c) {
            c.vsock.pci.reset();
        });
        for (const QString &name : {u"../lab"_s, u"a/b"_s, u".hidden"_s, u"lab\n"_s, u"a,share=off"_s, QString(41, u'a')}) {
            check(u"$.memoryBlock.name"_s, [&name](VmConfig &c) {
                c.memoryBlock.name = name;
            });
        }
        for (const int size : {0, -1, 3, 100, 2048}) {
            check(u"$.memoryBlock.sizeMiB"_s, [size](VmConfig &c) {
                c.memoryBlock.sizeMiB = size;
            });
        }
        check(u"$.smartcard"_s, [](VmConfig &c) {
            c.smartcard.pci.reset();
        });
        check(u"already holds another device"_s, [](VmConfig &c) {
            c.smartcard.pci = c.memoryBlock.pci;
        });
        for (const QString &name : {QString(), u"a,b"_s, u"a)"_s, u"a\"b"_s, QString(21, u'a')}) {
            check(u"$.smartcard.certificates"_s, [&name](VmConfig &c) {
                c.smartcard.certificates[1] = name;
            });
        }
        check(u"$.smartcard.folder"_s, [](VmConfig &c) {
            c.smartcard.folder = u"cards"_s;
        });
        check(u"$.smartcard"_s, [](VmConfig &c) {
            c.smartcard.source = CardSource::Reader;
        });

        // Its controller is its own, whatever the other USB devices use.
        QVERIFY(Allocator::setUsbController(config, UsbController::Ehci).has_value());
        // All of it goes along to another chipset.
        QVERIFY(Allocator::changeChipset(config, Chipset::I440fx, u"pc-i440fx-10.2"_s).has_value());
        QVERIFY2(config.check().has_value(), qPrintable(issueTexts(config.validate()).join(u'\n')));
        QVERIFY(config.vsock.number == 7 && config.memoryBlock.name == "lab"_L1 && config.smartcard.pci.has_value());

        QVERIFY(Allocator::setVsock(config, 0).has_value() && Allocator::setMemoryBlock(config, {}, 64).has_value()
                && Allocator::setSmartcard(config, {}).has_value());
        QVERIFY(config.vsock == VsockConfig{} && config.memoryBlock == MemoryBlockConfig{} && config.smartcard == SmartcardConfig{});
        QCOMPARE(Allocator::freeVsockNumber({}), 3);
        QCOMPARE(Allocator::freeVsockNumber({0, 3, 4, 6}), 5);
    }

    // SPC-2, SPC-3: whatever the settings say, the screen is offered on a socket and never on a port.
    void noPort()
    {
        VmConfig config = sampleConfig();
        const GenContext context{u"/vms/a"_s, u"/run/user/1000/pvm/a,port=5900"_s};
        QVERIFY(!CommandLine::qemuArguments(config, context).contains(u"-spice"_s));
        config.spiceScreen = true;
        const QStringList arguments = CommandLine::qemuArguments(config, context);
        QCOMPARE(arguments.count(u"-spice"_s), 1);
        const QString value = arguments.at(arguments.indexOf(u"-spice"_s) + 1);
        // The comma of the folder is doubled, so it is no option of its own.
        QCOMPARE(value, u"unix=on,addr=/run/user/1000/pvm/a,,port=5900/spice.sock,disable-ticketing=on,disable-copy-paste=on,disable-agent-file-xfer=on"_s);
        QVERIFY(CommandLine::socketPaths(config, context).contains(CommandLine::spiceScreenSocket(context.runtimeDir)));

        for (const QString &key : {u"spicePort"_s, u"port"_s}) {
            QJsonObject document = QJsonDocument::fromJson(config.toJson()).object();
            document.insert(key, 5900);
            QVERIFY(!VmConfig::fromJson(toBytes(document)).has_value());
        }
        const KnownVm vm = make(u"port"_s, config);
        QVERIFY(!hasProblem(vm, {vm}, u"spice"_s));
        for (const QString &option : {u"-spice"_s, u"--spice"_s}) {
            KnownVm own = vm;
            own.config->extraArgs = {option, u"port=5900,disable-ticketing=on"_s};
            QVERIFY(hasProblem(own, {own}, u"spice"_s));
        }
    }

    void checks()
    {
        VmConfig config = sampleConfig();
        QVERIFY(Allocator::setVsock(config, 5).has_value());
        const KnownVm vm = make(u"one"_s, config);
        qputenv("PLASMA_VM_VSOCK_DEVICE", "/nonexistent/vhost-vsock");
        QVERIFY(hasProblem(vm, {vm}, u"vsock"_s));
        QVERIFY(HostCheck::checkVsock().fix.contains("CONFIG_VHOST_VSOCK"_L1));
        const QString device = m_home.filePath(u"vhost-vsock"_s);
        writeTestFile(device, {});
        qputenv("PLASMA_VM_VSOCK_DEVICE", device.toUtf8());
        QVERIFY(!hasProblem(vm, {vm}, u"vsock"_s));
        QVERIFY(HostCheck::checkVsock().level == CheckLevel::Ok);

        VmConfig second = config;
        second.uuid = QUuid::createUuid();
        second.name = u"two"_s;
        const KnownVm other = make(u"two"_s, second);
        QVERIFY(hasProblem(vm, {vm, other}, u"vsock-number"_s));

        const QString cards = m_home.filePath(u"cards"_s);
        KnownVm reader = vm;
        QVERIFY(Allocator::setSmartcard(*reader.config, {CardSource::Certificates, cards, Hardware::usualCertificates()}).has_value());
        QVERIFY(hasProblem(reader, {reader}, u"smartcard"_s));
        writeTestFile(cards + u"/cert9.db"_s, "x");
        QVERIFY(!hasProblem(reader, {reader}, u"smartcard"_s));
    }

    /// A VM from elsewhere gets none of this without a yes; the screen for the user's own programs needs none.
    void agreement()
    {
        VmConfig config = sampleConfig();
        config.spiceScreen = true;
        const KnownVm vm = make(u"copied"_s, config);
        const auto open = [&vm](const VmConfig &present) {
            return LocalAccess::open(vm.folder, present);
        };
        const qsizetype usual = open(config).size();
        QVERIFY(Allocator::setVsock(config, 5).has_value());
        QCOMPARE(open(config).size(), usual + 1);
        QVERIFY(Allocator::setMemoryBlock(config, u"lab"_s, 1).has_value());
        QCOMPARE(open(config).size(), usual + 2);
        QVERIFY(Allocator::setSmartcard(config, {CardSource::Reader}).has_value());
        QCOMPARE(open(config).size(), usual + 3);
        QVERIFY(LocalAccess::agree(vm.folder, config).has_value());
        QVERIFY(open(config).isEmpty());
        // Another number is the same channel, another block of memory is another thing.
        QVERIFY(Allocator::setVsock(config, 6).has_value());
        QVERIFY(open(config).isEmpty());
        QVERIFY(Allocator::setMemoryBlock(config, u"other"_s, 1).has_value());
        QCOMPARE(open(config).size(), 1);
    }

    // SHM-1: one block for all VMs that name it, for as long as one of them has it.
    void memoryBlocks()
    {
        const QString one = runtimeDir(QUuid::createUuid());
        const QString two = runtimeDir(QUuid::createUuid());
        const MemoryBlockConfig block{u"lab"_s, 1};
        const QString file = Paths::memoryBlockDir() + u"/lab"_s;
        Status made = MemoryBlocks::prepare(block, one);
        QVERIFY2(made.has_value(), qPrintable(made ? QString() : made.error().message));
        QCOMPARE(QFileInfo(file).size(), 1024 * 1024);
        struct stat status{};
        QVERIFY(stat(QFile::encodeName(file).constData(), &status) == 0 && (status.st_mode & 0777) == 0600);
        QVERIFY(stat(QFile::encodeName(Paths::memoryBlockDir()).constData(), &status) == 0 && (status.st_mode & 0777) == 0700);
        QFile content(CommandLine::memoryBlockLink(one));
        QVERIFY(content.open(QIODevice::ReadWrite) && content.write("from one") == 8);
        content.close();

        QVERIFY(!MemoryBlocks::prepare({u"lab"_s, 2}, two).has_value());
        QVERIFY(MemoryBlocks::prepare(block, two).has_value());
        content.setFileName(CommandLine::memoryBlockLink(two));
        QVERIFY(content.open(QIODevice::ReadOnly));
        QCOMPARE(content.read(8), "from one");
        content.close();
        MemoryBlocks::dropUnused();
        QVERIFY(QFileInfo::exists(file));

        // The first one stops, then the other: only then is it gone.
        QVERIFY(QDir(one).removeRecursively());
        MemoryBlocks::dropUnused();
        QVERIFY(QFileInfo::exists(file));
        VmControl::removeRuntimeDir(QUuid::fromString(QFileInfo(two).fileName()));
        QVERIFY(!QFileInfo::exists(file) && !QFileInfo::exists(two));

        // What a computer that went off left behind has another size and other content.
        writeTestFile(file, "old");
        const QString three = runtimeDir(QUuid::createUuid());
        QVERIFY(MemoryBlocks::prepare(block, three).has_value());
        content.setFileName(file);
        QVERIFY(content.open(QIODevice::ReadOnly));
        QCOMPARE(content.read(3), QByteArray(3, '\0'));
        content.close();
        QVERIFY(QDir(three).removeRecursively());
        MemoryBlocks::dropUnused();
    }

    /// Every user can write in /dev/shm, so somebody else can have been first.
    void foreignMemory()
    {
        const QString usual = Paths::memoryBlockDir();
        const QString open = m_home.filePath(u"open"_s);
        QVERIFY(QDir().mkpath(open));
        QCOMPARE(chmod(QFile::encodeName(open).constData(), 0777), 0);
        const QString link = m_home.filePath(u"link"_s);
        QVERIFY(QDir().mkpath(usual) && QFile::link(usual, link));
        const QString vm = runtimeDir(QUuid::createUuid());
        for (const QString &folder : {open, link}) {
            qputenv("PLASMA_VM_MEMORY_BLOCK_DIR", folder.toUtf8());
            QVERIFY(!MemoryBlocks::prepare({u"lab"_s, 1}, vm).has_value());
            QVERIFY(!QFileInfo::exists(folder + u"/lab"_s));
        }
        qputenv("PLASMA_VM_MEMORY_BLOCK_DIR", usual.toUtf8());
        // A link in place of the memory leads nowhere either.
        const QString victim = m_home.filePath(u"victim"_s);
        writeTestFile(victim, "keep");
        QCOMPARE(chmod(QFile::encodeName(usual).constData(), 0700), 0);
        QVERIFY(QFile::link(victim, usual + u"/lab"_s));
        QVERIFY(MemoryBlocks::prepare({u"lab"_s, 1}, vm).has_value());
        QCOMPARE(QFileInfo(victim).size(), 4);
        QVERIFY(!QFileInfo(usual + u"/lab"_s).isSymLink());
    }

    // SPC-1.
    void otherViewer()
    {
        const QString record = m_home.filePath(u"viewer.txt"_s);
        const QString viewer = m_home.filePath(u"remote-viewer"_s);
        writeTestFile(viewer,
                      "#!/bin/sh\nprintf '%s\\n' \"$@\" > '" + record.toUtf8() + ".new' && mv '" + record.toUtf8() + ".new' '" + record.toUtf8() + "'\n");
        QFile::setPermissions(viewer, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        qputenv("PLASMA_VM_REMOTE_VIEWER", viewer.toUtf8());
        KnownVm vm = make(u"seen"_s, sampleConfig());
        Status opened = OtherViewer::open(vm);
        QVERIFY(!opened && opened.error().message.contains(u"spice on"_s));
        vm.config->spiceScreen = true;
        QVERIFY(!OtherViewer::isPossible(*vm.config) && !OtherViewer::open(vm).has_value());
        const QString socket = CommandLine::spiceScreenSocket(runtimeDir(vm.config->uuid));
        writeTestFile(socket, {});
        QVERIFY(OtherViewer::isPossible(*vm.config));
        opened = OtherViewer::open(vm);
        QVERIFY2(opened.has_value(), qPrintable(opened ? QString() : opened.error().fullText()));
        QTRY_VERIFY(QFileInfo::exists(record));
        QFile file(record);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(file.readAll()), u"--title\n%1\nspice+unix://%2\n"_s.arg(vm.config->name, socket));
        qputenv("PLASMA_VM_REMOTE_VIEWER", "/nonexistent/remote-viewer");
        QVERIFY(OtherViewer::open(vm).error().message.contains(u"virt-viewer"_s));
    }

private:
    static bool hasProblem(const KnownVm &vm, const QList<KnownVm> &all, const QString &id)
    {
        return std::ranges::contains(HostCheck::preflight(vm, all), id, &CheckResult::id);
    }

    [[nodiscard]] KnownVm make(const QString &name, const VmConfig &config) const
    {
        KnownVm vm;
        vm.folder = m_home.filePath(u"vms/"_s + name);
        vm.config = config;
        (void)VmStore::create(vm.folder, config);
        return vm;
    }

    static QString runtimeDir(const QUuid &uuid)
    {
        const QString path = Paths::runtimeDir(uuid).value_or(QString());
        QDir().mkpath(path);
        return path;
    }

    QTemporaryDir m_home;
};

QTEST_GUILESS_MAIN(LinksTest)

#include "linkstest.moc"
