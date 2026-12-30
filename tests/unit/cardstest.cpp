// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "setup/cards.h"
#include "config/allocator.h"
#include "config/hardware.h"
#include "host/hostcards.h"
#include "host/hostsetup.h"
#include "inventedcards.h"
#include "qemu/commandline.h"
#include "registry/localaccess.h"
#include "testsupport.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

using namespace PlasmaVm;
using namespace Qt::StringLiterals;

namespace
{

HostCards::Card only(const QList<HostCards::Card> &cards)
{
    return cards.size() == 1 ? cards.constFirst() : HostCards::Card{};
}

} // namespace

class CardsTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void names()
    {
        const InventedCards invented;
        addGraphics(invented);
        const HostCards::Card card = only(HostCards::read(invented.source()));
        QCOMPARE(card.name, u"Example Maker Graphics One"_s);
        QCOMPARE(card.address, u"0000:01:00.0"_s);
        QCOMPARE(card.functions, (QList<int>{0, 1}));
        QCOMPARE(card.drivers, (QStringList{u"nouveau"_s, u"snd_hda_intel"_s}));
        QCOMPARE(card.problem, QString());
        QCOMPARE(HostCards::title(card), u"Example Maker Graphics One (01:00.0)"_s);
        // Neither a variant of a card nor a class is a card.
        const auto names =
            HostCards::parseNames("1111  A\n# A remark\n\t0001  B\n\t\t0001 0002  C\nC 03  D\n\t0004  E\n", {u"1111:0001"_s, u"0001:0002"_s, u"C 03:0004"_s});
        QCOMPARE(names, (QHash<QString, QString>{{u"1111:0001"_s, u"A B"_s}}));
        QVERIFY(HostCards::parseNames("\t0001  B\n1111", {u":0001"_s}).isEmpty());
    }

    void refused()
    {
        const InventedCards invented;
        const Cards::Computer computer = invented.computer();
        invented.add(u"0000:00:00.0"_s, "3333", "0001", "060000", 0);
        invented.add(u"0000:00:1f.0"_s, "3333", "0002", "060100", 1);
        invented.add(u"0000:00:1f.3"_s, "3333", "0003", "040300", 1);
        // Sound beside a part of the board is in the list, with the reason why it stays.
        const HostCards::Card sound = only(HostCards::read(invented.source()));
        QCOMPARE(sound.address, u"0000:00:1f.3"_s);
        QCOMPARE(sound.functions, QList<int>{3});
        QCOMPARE(sound.problem, HostCards::problemText(u"board"_s, HostCards::title(sound), {}));
        QCOMPARE(computer.judge("0000:00:1f.3").obstacle, Cards::Obstacle::Board);
        QCOMPARE(computer.judge("0000:09:00.0").obstacle, Cards::Obstacle::NotThere);

        // A bridge in the group may stay, another card may not.
        invented.add(u"0000:00:01.0"_s, "3333", "0004", "060400", 10);
        addGraphics(invented);
        QCOMPARE(computer.judge("0000:01:00.0").obstacle, Cards::Obstacle::None);
        invented.add(u"0000:03:00.0"_s, "2222", "0003", "010601", 10, u"ahci"_s);
        QCOMPARE(computer.judge("0000:01:00.0"), (Cards::Judgement{.obstacle = Cards::Obstacle::SharedGroup, .detail = "0000:03:00.0"}));
        const QList<HostCards::Card> cards = HostCards::read(invented.source());
        QVERIFY(HostCards::find(cards, u"01:00.0"_s)->problem.contains(u"03:00.0"_s));
    }

    // A laptop: the touchpad is behind an I2C controller, and the wireless network shares its place with memory of the chipset.
    void chipset()
    {
        const InventedCards invented;
        const Cards::Computer computer = invented.computer();
        invented.add(u"0000:00:04.0"_s, "3333", "0001", "118000", 1);
        invented.add(u"0000:00:12.0"_s, "3333", "0002", "070000", 2);
        invented.add(u"0000:00:14.0"_s, "3333", "0003", "0c0330", 3, u"xhci_hcd"_s);
        invented.add(u"0000:00:14.2"_s, "3333", "0004", "050000", 3);
        invented.add(u"0000:00:14.3"_s, "3333", "0005", "028000", 4, u"iwlwifi"_s);
        invented.add(u"0000:00:15.0"_s, "3333", "0006", "0c8000", 5);
        invented.add(u"0000:00:15.1"_s, "3333", "0007", "0c8000", 5);
        // Serial ports in a slot are a card like any other.
        invented.add(u"0000:07:00.0"_s, "3333", "0008", "070002", 6, u"serial"_s);
        const QList<HostCards::Card> cards = HostCards::read(invented.source());
        QStringList addresses;
        for (const HostCards::Card &card : cards) {
            addresses.append(HostCards::shortAddress(card.address));
        }
        QCOMPARE(addresses, (QStringList{u"00:14.0"_s, u"00:14.3"_s, u"07:00.0"_s}));
        const Result<HostCards::Card> wireless = HostCards::find(cards, u"00:14.3"_s);
        QCOMPARE(wireless->drivers, QStringList{u"iwlwifi"_s});
        QVERIFY(!wireless->problem.isEmpty() && !cards.at(0).problem.isEmpty() && cards.at(2).problem.isEmpty());
        QVERIFY(!HostCards::check(HostCards::choice(*wireless, false, 0, {}), cards).has_value());
        // The part with rights says the same, also to somebody who goes past the list.
        for (const char *const address : {"0000:00:04.0", "0000:00:12.0", "0000:00:14.0", "0000:00:14.3", "0000:00:15.0", "0000:00:15.1"}) {
            QCOMPARE(computer.judge(address).obstacle, Cards::Obstacle::Board);
        }
        QCOMPARE(computer.judge("0000:07:00.0").obstacle, Cards::Obstacle::None);
    }

    void screens()
    {
        const InventedCards invented;
        addGraphics(invented);
        const Cards::Computer computer = invented.computer();
        invented.addProcess(u"77"_s, "compositor", u"/dev/dri/renderD129"_s);
        invented.addProcess(u"78"_s, "editor", u"/dev/null"_s);
        QCOMPARE(computer.judge("0000:01:00.0"), (Cards::Judgement{.obstacle = Cards::Obstacle::OpenBy, .detail = "compositor"}));
        const QString connector = InventedCards::place(u"0000:01:00.0"_s) + u"drm/card1/card1-DP-1/"_s;
        invented.write(connector + u"status"_s, "connected\n");
        invented.write(connector + u"enabled"_s, "enabled\n");
        QCOMPARE(computer.judge("0000:01:00.0").obstacle, Cards::Obstacle::Screen);
        invented.write(connector + u"enabled"_s, "disabled\n");
        QCOMPARE(computer.judge("0000:01:00.0").obstacle, Cards::Obstacle::OpenBy);
        invented.write(InventedCards::place(u"0000:01:00.0"_s) + u"boot_vga"_s, "1\n");
        QCOMPARE(computer.judge("0000:01:00.0").obstacle, Cards::Obstacle::Screen);
    }

    void taken()
    {
        const InventedCards invented;
        addGraphics(invented);
        invented.link(InventedCards::place(u"0000:01:00.0"_s) + u"driver"_s, u"../../../../bus/pci/drivers/vfio-pci"_s);
        QCOMPARE(invented.computer().judge("0000:01:00.0").obstacle, Cards::Obstacle::None);
        invented.addProcess(u"77"_s, "qemu", u"/dev/vfio/10"_s);
        QCOMPARE(invented.computer().judge("0000:01:00.0").obstacle, Cards::Obstacle::Taken);
    }

    void diskInUse()
    {
        const InventedCards invented;
        invented.add(u"0000:03:00.0"_s, "2222", "0003", "010601", 12, u"ahci"_s);
        const QString disk = InventedCards::place(u"0000:03:00.0"_s) + u"ata1/block/sdz"_s;
        invented.write(disk + u"/dev"_s, "8:0\n");
        invented.write(disk + u"/sdz1/dev"_s, "8:1\n");
        invented.write(disk + u"/sdz1/partition"_s, "1\n");
        invented.link(u"sys/class/block/sdz"_s, u"../../bus/pci/devices/0000:03:00.0/ata1/block/sdz"_s);
        invented.link(u"sys/class/block/sdz1"_s, u"../../bus/pci/devices/0000:03:00.0/ata1/block/sdz/sdz1"_s);
        QCOMPARE(invented.computer().disksOf("0000:03:00.0"), std::vector<std::string>{"sdz"});
        QCOMPARE(only(HostCards::read(invented.source())).problem, QString());
        invented.write(u"proc/self/mountinfo"_s, "30 1 8:1 / /data rw - ext4 /dev/sdz1 rw\n");
        QVERIFY(only(HostCards::read(invented.source())).problem.contains(u"sdz"_s));
    }

    void parts()
    {
        const InventedCards invented;
        addDividable(invented, 2);
        const Cards::Computer computer = invented.computer();
        // The parts themselves are not in the list.
        HostCards::Card card = only(HostCards::read(invented.source()));
        QCOMPARE(card.maxParts, 7);
        QCOMPARE(card.parts, 2);
        QCOMPARE(card.freeParts, 2);
        QVERIFY(!card.problem.isEmpty());
        QCOMPARE(card.partProblem, QString());
        QCOMPARE(computer.judge("0000:02:10.0"), (Cards::Judgement{.obstacle = Cards::Obstacle::IsPart, .detail = "0000:02:00.0"}));
        QCOMPARE(computer.partsOf("0000:02:00.0").size(), std::size_t(2));

        const CardConfig wanted = HostCards::choice(card, true, 99, u"52:54:00:00:00:01"_s);
        QCOMPARE(wanted.makeParts, 7);
        QVERIFY(HostCards::check(wanted, {card}).has_value());

        // One is with a VM, and the other one is used here.
        invented.link(InventedCards::place(u"0000:02:10.0"_s) + u"driver"_s, u"../../../../bus/pci/drivers/vfio-pci"_s);
        invented.link(InventedCards::place(u"0000:02:10.1"_s) + u"driver"_s, u"../../../../bus/pci/drivers/igbvf"_s);
        invented.addInterface(u"0000:02:10.1"_s, u"lan9v1"_s, true);
        card = only(HostCards::read(invented.source()));
        QCOMPARE(card.freeParts, 0);
        QVERIFY(!HostCards::check(wanted, {card}).has_value());
        invented.addInterface(u"0000:02:10.1"_s, u"lan9v1"_s, false);
        QCOMPARE(only(HostCards::read(invented.source())).freeParts, 1);

        // A part has no connection while the port is off.
        invented.addInterface(u"0000:02:00.0"_s, u"lan9"_s, false);
        QVERIFY(only(HostCards::read(invented.source())).partProblem.contains(u"lan9"_s));
    }

    void missing()
    {
        const InventedCards without(false);
        addGraphics(without);
        QVERIFY(HostCards::missing(without.source()).has_value());
        QVERIFY(!only(HostCards::read(without.source())).problem.isEmpty());

        const InventedCards invented;
        addGraphics(invented);
        QVERIFY(HostCards::missing(invented.source())->advice.contains(u"CONFIG_VFIO_PCI"_s));
        invented.write(u"lib/modules/6.0-test/modules.dep"_s, "kernel/drivers/vfio/pci/vfio-pci.ko: kernel/drivers/vfio/vfio.ko\n");
        QVERIFY(!HostCards::missing(invented.source()).has_value());
    }

    void anotherCard()
    {
        const InventedCards invented;
        addGraphics(invented);
        const QList<HostCards::Card> cards = HostCards::read(invented.source());
        CardConfig wanted = HostCards::choice(only(cards), false, 0, {});
        QVERIFY(HostCards::check(wanted, cards).has_value());
        QVERIFY(!HostCards::check(wanted, {}).has_value());
        // Both functions are in one group.
        QVERIFY(!HostCards::check(wanted, cards, true).has_value());
        wanted.productId = u"0009"_s;
        QVERIFY(!HostCards::check(wanted, cards).has_value());
        QVERIFY(HostCards::find(cards, u"01:00.1"_s).has_value());
        QVERIFY(HostCards::find(cards, u"0000:01:00.0"_s).has_value());
        QVERIFY(!HostCards::find(cards, u"0"_s).has_value());
    }

    void renderers()
    {
        const InventedCards invented;
        addGraphics(invented);
        invented.add(u"0000:05:00.0"_s, "1111", "0001", "030000", 15);
        invented.write(InventedCards::place(u"0000:05:00.0"_s) + u"boot_vga"_s, "1\n");
        invented.write(InventedCards::place(u"0000:05:00.0"_s) + u"drm/renderD128/dev"_s, "226:128\n");
        const QList<HostCards::Renderer> found = HostCards::renderers(invented.source());
        QCOMPARE(found.size(), 2);
        QCOMPARE(found.constFirst().node, u"/dev/dri/renderD128"_s);
        QVERIFY(found.constFirst().isMain);
        QCOMPARE(found.constLast().address, u"0000:01:00.0"_s);
    }

    void addresses_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<bool>("right");
        QTest::newRow("right") << u"0000:01:00.0"_s << true;
        QTest::newRow("letters") << u"0001:ff:1f.7"_s << true;
        QTest::newRow("function") << u"0000:01:00.8"_s << false;
        QTest::newRow("upper") << u"0000:0A:00.0"_s << false;
        QTest::newRow("folder") << u"0000:01:00.0/.."_s << false;
        QTest::newRow("dots") << u"../../../../"_s << false;
        QTest::newRow("line") << u"0000:01:00.0\n"_s << false;
        QTest::newRow("empty") << QString() << false;
    }
    void addresses()
    {
        QFETCH(const QString, text);
        QFETCH(const bool, right);
        QCOMPARE(Cards::isAddress(text.toStdString()), right);
        QCOMPARE(isCardAddress(text), right);
    }

    void settings()
    {
        const InventedCards invented;
        addGraphics(invented);
        addDividable(invented, 0);
        const QList<HostCards::Card> cards = HostCards::read(invented.source());
        VmConfig config = TestSupport::sampleConfig();
        const VmConfig before = config;
        QVERIFY(Allocator::addCard(config, HostCards::choice(cards.at(0), false, 0, {})));
        QVERIFY(!Allocator::addCard(config, HostCards::choice(cards.at(0), false, 0, {})));
        const CardConfig part = HostCards::choice(cards.at(1), true, 4, u"52:54:00:00:00:01"_s);
        QVERIFY(Allocator::addCard(config, part));
        QVERIFY(Allocator::addCard(config, part));
        QCOMPARE(config.cards.constLast().id, u"card2"_s);
        QCOMPARE(*VmConfig::fromJson(config.toJson()), config);

        // The part with rights gets places and numbers, and no paths.
        const QList<CardRequest> requests = CommandLine::cardRequests(config);
        QCOMPARE(requests.at(0).request, u"card=0000:01:00.0=1111:0001"_s);
        QCOMPARE(requests.at(1).request, u"part=0000:02:00.0=2222:0001=4=52:54:00:00:00:01"_s);

        QVERIFY(!Hardware::stateObstacle(config).isEmpty());
        QVERIFY(Hardware::stateObstacle(before).isEmpty());
        // Two parts of one card are one question.
        QCOMPARE(LocalAccess::things({}, config).size() - LocalAccess::things({}, before).size(), 2);

        // Every card has a place in the other chipset too.
        const Chipset other = config.machine.chipset == Chipset::Q35 ? Chipset::I440fx : Chipset::Q35;
        VmConfig moved = config;
        moved.uefi.reset();
        moved.machine.firmware = Firmware::Bios;
        moved.tpm.enabled = false;
        moved.machine.iommu = Iommu::None;
        const Status changed = Allocator::changeChipset(moved, other, u"pc-i440fx-10.0"_s);
        QVERIFY2(changed.has_value(), changed ? "" : qPrintable(changed.error().fullText()));
        QCOMPARE(moved.cards.size(), 3);
        QVERIFY(moved.check().has_value());
    }

    void lockedMemory()
    {
        VmConfig config = TestSupport::sampleConfig();
        config.memory.sizeMiB = 2048;
        CardConfig card;
        card.functions = {0, 1};
        config.cards = {card};
        QCOMPARE(CommandLine::lockedMiB(config), 2048 + 1024);
        config.memory.maximumMiB = 8192;
        QCOMPARE(CommandLine::lockedMiB(config), 8192 + 1024);
        config.machine.iommu = Iommu::Intel;
        QCOMPARE(CommandLine::lockedMiB(config), (2 * 8192) + 1024);
    }

    void asking_data()
    {
        QTest::addColumn<QByteArray>("script");
        QTest::addColumn<QStringList>("given");
        QTest::addColumn<QString>("error");
        QTest::newRow("given") << QByteArray("echo 0000:01:00.0; echo 0000:02:10.1") << QStringList{u"0000:01:00.0"_s, u"0000:02:10.1"_s} << QString();
        QTest::newRow("too few") << QByteArray("echo 0000:01:00.0") << QStringList() << u"could not be given"_s;
        QTest::newRow("no address") << QByteArray("echo x; echo y,id=z") << QStringList() << u"could not be given"_s;
        QTest::newRow("dismissed") << QByteArray("exit 126") << QStringList() << u"no administrator agreed"_s;
        QTest::newRow("problem") << QByteArray("echo problem open-by 0000:07:00.0 one, two; exit 65") << QStringList()
                                 << u"These programs use the card 07:00.0: one, two."_s;
        QTest::newRow("failed") << QByteArray("echo broken >&2; exit 73") << QStringList() << u"broken"_s;
    }
    void asking()
    {
        QFETCH(const QByteArray, script);
        QFETCH(const QStringList, given);
        QFETCH(const QString, error);
        const InventedCards invented;
        const QString asker = QDir(invented.root()).filePath(u"asker"_s);
        invented.write(u"asker"_s, "#!/bin/sh\nshift\nprintf '%s\\n' \"$@\" > \"$(dirname \"$0\")/asked\"\n" + script + '\n');
        QVERIFY(QFile::setPermissions(asker, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        qputenv("PLASMA_VM_PKEXEC", asker.toLocal8Bit());
        qputenv("PLASMA_VM_SETUP", asker.toLocal8Bit());
        qputenv("PLASMA_VM_HOST_ROOT", invented.root().toLocal8Bit());
        const auto restore = qScopeGuard([] {
            qunsetenv("PLASMA_VM_PKEXEC");
            qunsetenv("PLASMA_VM_SETUP");
            qunsetenv("PLASMA_VM_HOST_ROOT");
        });
        const Result<QStringList> answer = HostSetup::takeCards({{u"card0"_s, u"card=a"_s}, {u"card1"_s, u"part=b"_s}}, 3072);
        QCOMPARE(answer.value_or(QStringList()), given);
        if (!answer) {
            QVERIFY2(answer.error().fullText().contains(error), qPrintable(answer.error().fullText()));
        }
        QFile asked(QDir(invented.root()).filePath(u"asked"_s));
        QVERIFY(asked.open(QIODevice::ReadOnly));
        QCOMPARE(asked.readAll(), QByteArray("take-cards\n3072\ncard=a\npart=b\n"));
    }
};

QTEST_GUILESS_MAIN(CardsTest)
#include "cardstest.moc"
