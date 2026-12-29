// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "testsupport.h"

#include "config/vmstore.h"
#include "manage/networkmap.h"
#include "registry/groups.h"
#include "registry/registry.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::TestSupport;

class RegistryTest : public QObject
{
    Q_OBJECT

private:
    static QString makeVm(const QString &location, const QString &name, const QUuid &uuid = QUuid::createUuid())
    {
        VmConfig config = sampleConfig();
        config.name = name;
        config.uuid = uuid;
        const QString folder = QDir(location).filePath(name);
        if (!VmStore::create(folder, config).has_value()) {
            return {};
        }
        return folder;
    }

    static Registry registryIn(const QTemporaryDir &temp)
    {
        return *Registry::fromJson(QByteArrayLiteral(R"({"formatVersion":1,"locations":[],"folders":[]})"), temp.filePath(u"registry.json"_s));
    }

private Q_SLOTS:
    void missingFileGivesTheDefault()
    {
        QTemporaryDir temp;
        const Result<Registry> registry = Registry::load(temp.filePath(u"none.json"_s));
        QVERIFY(registry.has_value());
        QCOMPARE(registry->locations().size(), 1);
        QVERIFY(registry->locations().constFirst().endsWith(u"/VM"_s));
        // REG-2: nothing is created by merely loading.
        QVERIFY(!QFileInfo::exists(temp.filePath(u"none.json"_s)));
    }

    void saveAndLoad()
    {
        QTemporaryDir temp;
        Registry registry = registryIn(temp);
        QVERIFY(registry.addLocation(temp.filePath(u"vms"_s)).has_value());
        const QString folder = makeVm(temp.filePath(u"elsewhere"_s), u"single"_s);
        QVERIFY(registry.registerFolder(folder).has_value());
        QVERIFY(registry.save().has_value());

        const Result<Registry> loaded = Registry::load(temp.filePath(u"registry.json"_s));
        QVERIFY(loaded.has_value());
        QCOMPARE(loaded->locations(), QStringList{temp.filePath(u"vms"_s)});
        QCOMPARE(loaded->folders(), QStringList{folder});
    }

    void rejectsBadFiles_data()
    {
        QTest::addColumn<QByteArray>("content");
        QTest::newRow("not json") << QByteArray("hello");
        QTest::newRow("array") << QByteArray("[]");
        QTest::newRow("no version") << QByteArray(R"({"locations":[],"folders":[]})");
        QTest::newRow("newer version") << QByteArray(R"({"formatVersion":2,"locations":[],"folders":[]})");
        QTest::newRow("unknown key") << QByteArray(R"({"formatVersion":1,"locations":[],"folders":[],"x":1})");
        QTest::newRow("relative path") << QByteArray(R"({"formatVersion":1,"locations":["vms"],"folders":[]})");
        QTest::newRow("path not a string") << QByteArray(R"({"formatVersion":1,"locations":[5],"folders":[]})");
        QTest::newRow("control character") << QByteArray("{\"formatVersion\":1,\"locations\":[\"/a\\nb\"],\"folders\":[]}");
        QTest::newRow("missing folders") << QByteArray(R"({"formatVersion":1,"locations":[]})");
    }

    void rejectsBadFiles()
    {
        QFETCH(QByteArray, content);
        const Result<Registry> registry = Registry::fromJson(content, u"/tmp/registry.json"_s);
        QVERIFY(!registry.has_value());
        QCOMPARE(registry.error().code, ErrorCode::InvalidConfig);
    }

    void addAndRemove()
    {
        QTemporaryDir temp;
        Registry registry = registryIn(temp);
        QVERIFY(registry.addLocation(temp.path()).has_value());
        QCOMPARE(registry.addLocation(temp.path() + u"/."_s).error().code, ErrorCode::WrongState);
        QVERIFY(registry.removeLocation(temp.path()).has_value());
        QCOMPARE(registry.removeLocation(temp.path()).error().code, ErrorCode::NotFound);
        // Only folders that hold a VM can be registered.
        QCOMPARE(registry.registerFolder(temp.path()).error().code, ErrorCode::NotFound);
    }

    // REG-3: direct subfolders only, plus registered folders.
    void discovery()
    {
        QTemporaryDir temp;
        const QString location = temp.filePath(u"vms"_s);
        makeVm(location, u"alpha"_s);
        makeVm(location, u"beta"_s);
        makeVm(location + u"/nested"_s, u"deep"_s);
        QVERIFY(QDir(location).mkpath(u"not-a-vm"_s));
        const QString single = makeVm(temp.filePath(u"other"_s), u"gamma"_s);

        Registry registry = registryIn(temp);
        QVERIFY(registry.addLocation(location).has_value());
        QVERIFY(registry.registerFolder(single).has_value());

        const Discovery found = registry.discover();
        QStringList names;
        for (const KnownVm &vm : found.vms) {
            QVERIFY(vm.usable());
            names.append(vm.config->name);
        }
        QCOMPARE(names, (QStringList{u"alpha"_s, u"beta"_s, u"gamma"_s}));
        QVERIFY(found.problems.isEmpty());
    }

    // REG-10: what is saved is read again as the same.
    void pathsAreCleanedOnce()
    {
        QTemporaryDir temp;
        const QString file = temp.filePath(u"registry.json"_s);
        QFile written(file);
        QVERIFY(written.open(QIODevice::WriteOnly));
        const QString slashes(2, u'/');
        const QString text = uR"({"formatVersion": 1, "locations": ["%1.%1a", "/b/../c%1", "/x/.%1..%1y"], "folders": []})"_s.arg(slashes);
        written.write(text.toUtf8());
        written.close();
        const Result<Registry> registry = Registry::load(file);
        QVERIFY2(registry.has_value(), registry ? "" : qPrintable(registry.error().fullText()));
        QCOMPARE(registry->locations(), (QStringList{u"/a"_s, u"/c"_s, u"/y"_s}));
    }

    // REG-4: problems are reported, never hidden.
    void problemsAreListed()
    {
        QTemporaryDir temp;
        const QString location = temp.filePath(u"vms"_s);
        const QString broken = makeVm(location, u"broken"_s);
        QFile file(VmStore::configPath(broken));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("{ this is not json");
        file.close();

        Registry registry = registryIn(temp);
        QVERIFY(registry.addLocation(location).has_value());
        QVERIFY(registry.addLocation(temp.filePath(u"unmounted"_s)).has_value());

        const Discovery found = registry.discover();
        QCOMPARE(found.vms.size(), 1);
        QVERIFY(!found.vms.at(0).config.has_value());
        QVERIFY(found.vms.at(0).error.has_value());
        QVERIFY(!found.vms.at(0).usable());
        QCOMPARE(found.problems.size(), 1);
        QCOMPARE(found.problems.at(0).location, temp.filePath(u"unmounted"_s));
    }

    void registeredFolderThatVanished()
    {
        QTemporaryDir temp;
        const QString single = makeVm(temp.filePath(u"other"_s), u"gamma"_s);
        Registry registry = registryIn(temp);
        QVERIFY(registry.registerFolder(single).has_value());
        QVERIFY(QDir(single).removeRecursively());
        const Discovery found = registry.discover();
        QCOMPARE(found.vms.size(), 1);
        QVERIFY(found.vms.at(0).error.has_value());
    }

    // CFG-4: a copied folder shares the identity and is marked.
    void duplicatesAreMarked()
    {
        QTemporaryDir temp;
        const QString location = temp.filePath(u"vms"_s);
        const QUuid uuid = QUuid::createUuid();
        makeVm(location, u"original"_s, uuid);
        makeVm(location, u"copy"_s, uuid);
        makeVm(location, u"other"_s);
        makeVm(temp.filePath(u"second"_s), u"OTHER"_s);

        Registry registry = registryIn(temp);
        QVERIFY(registry.addLocation(location).has_value());
        QVERIFY(registry.addLocation(temp.filePath(u"second"_s)).has_value());

        const Discovery found = registry.discover();
        QCOMPARE(found.vms.size(), 4);
        for (const KnownVm &vm : found.vms) {
            const QString name = vm.config->name;
            QCOMPARE(vm.duplicateUuid, name == u"original"_s || name == u"copy"_s);
            // Names are compared without regard to case.
            QCOMPARE(vm.duplicateName, name.toLower() == u"other"_s);
            QVERIFY(!vm.usable());
        }
    }

    void sameFolderThroughLocationAndRegistration()
    {
        QTemporaryDir temp;
        const QString location = temp.filePath(u"vms"_s);
        const QString folder = makeVm(location, u"alpha"_s);
        Registry registry = registryIn(temp);
        QVERIFY(registry.addLocation(location).has_value());
        QVERIFY(registry.registerFolder(folder).has_value());
        const Discovery found = registry.discover();
        QCOMPARE(found.vms.size(), 1);
        QVERIFY(found.vms.at(0).usable());
    }

    // MAP-1: what the drawing shows, and that nothing lands on something else.
    void networkMap()
    {
        const auto card = [](const QString &id, NicBackend backend, const QString &network, const NetworkPort &port = {}) {
            NicConfig nic;
            nic.id = id;
            nic.backend = backend;
            (backend == NicBackend::Bridge ? nic.bridge : nic.network) = network;
            nic.port = port;
            return nic;
        };
        QList<VmConfig> vms;
        const auto add = [&vms](const QString &name, const QList<NicConfig> &nics) {
            VmConfig config = sampleConfig();
            config.name = name;
            config.uuid = QUuid::createUuid();
            config.nics = nics;
            vms.append(config);
        };
        NicConfig host = card(u"net1"_s, NicBackend::Internal, u"lab"_s, {.use = PortUse::Trunk, .vlan = 5, .trunk = u"10,20-30"_s});
        host.hostInterface = u"tap0"_s;
        add(u"router"_s, {card(u"net0"_s, NicBackend::Bridge, u"br0"_s), host});
        NicConfig bad = card(u"net0"_s, NicBackend::Internal, u"lab"_s, {.use = PortUse::Vlan, .vlan = 10});
        bad.port.toGuest.delayMs = 20;
        bad.cable = false;
        add(u"client"_s, {bad, card(u"net1"_s, NicBackend::None, {})});
        add(u"alone"_s, {card(u"net0"_s, NicBackend::Passt, {})});
        add(u"nothing"_s, {});

        QList<NetworkMap::Source> sources;
        for (const VmConfig &vm : std::as_const(vms)) {
            sources.append({u"/vm/"_s + vm.name, &vm});
        }
        const NetworkMap map = NetworkMap::from(sources);
        QCOMPARE(map.machines.size(), 4);
        QCOMPARE(map.networks.size(), 3);
        QCOMPARE(map.networks.at(0).kind, NetworkMap::Kind::Nat);
        QCOMPARE(map.networks.at(1).key, u"bridge:br0"_s);
        QCOMPARE(map.networks.at(2).hostInterfaces, QStringList{u"tap0"_s});
        QCOMPARE(map.networks.at(2).vlans, (QStringList{u"5"_s, u"10"_s, u"20-30"_s}));
        QCOMPARE(map.cards.size(), 5);
        QVERIFY(map.cards.at(2).isBad && !map.cards.at(2).cable);
        QVERIFY(map.cards.at(3).network.isEmpty());
        QCOMPARE(NetworkMap::portText(map.cards.at(2).port), u"VLAN 10"_s);

        for (int i = 0; i < 60; ++i) {
            add(u"many%1"_s.arg(i), i % 3 == 0 ? QList<NicConfig>() : QList<NicConfig>{card(u"net0"_s, NicBackend::Internal, u"net%1"_s.arg(i % 7))});
        }
        sources.clear();
        for (const VmConfig &vm : std::as_const(vms)) {
            sources.append({u"/vm/"_s + vm.name, &vm});
        }
        const NetworkMap large = NetworkMap::from(sources);
        const QList<QPointF> places = large.arrange().values();
        QCOMPARE(places.size(), large.machines.size() + large.networks.size());
        for (qsizetype i = 0; i < places.size(); ++i) {
            for (qsizetype j = i + 1; j < places.size(); ++j) {
                const QPointF distance = places.at(i) - places.at(j);
                QVERIFY(std::abs(distance.x()) > 180 || std::abs(distance.y()) > 80);
            }
        }
    }

    // MAP-4: the places are remembered, and a damaged file is not trusted.
    void placesOfTheMap()
    {
        MapPlaces places;
        QCOMPARE(MapPlaces::load().value(), places);
        places.places.insert(u"nat"_s, {10, -250});
        places.places.insert(u"internal:lab"_s, {0, 40});
        QVERIFY(places.save().has_value());
        QCOMPARE(MapPlaces::load().value(), places);
        QCOMPARE(MapPlaces::fromJson(R"({"version":1,"places":{"a":[1,2],"b":[1e300,0],"c":"x","d":[1]}})").value().places.size(), 1);
        QVERIFY(!MapPlaces::fromJson("{}").has_value());
        QVERIFY(!MapPlaces::fromJson(R"({"version":2})").has_value());
    }

    // USE-4.
    // ORD-1: the order belongs to the group, and is lost when a VM leaves it.
    void orderOfAGroup()
    {
        Groups groups;
        const QUuid one = QUuid::createUuid();
        const QUuid two = QUuid::createUuid();
        QVERIFY(!groups.setStep(one, GroupStep{1, 0, false}).has_value());
        QVERIFY(groups.assign(one, u"lab"_s).has_value() && groups.assign(two, u"lab"_s).has_value());
        const QByteArray without = groups.toJson();
        QVERIFY(!without.contains("steps") && !groups.hasOrder(u"lab"_s));
        QVERIFY(groups.setStep(one, GroupStep{2, 30, false}).has_value());
        QVERIFY(groups.setStep(two, GroupStep{1, 0, true}).has_value());
        QVERIFY(!groups.setStep(two, GroupStep{1, GroupStep::MaxWaitSec + 1, false}).has_value());
        QVERIFY(!groups.setStep(two, GroupStep{-1, 0, false}).has_value());
        QVERIFY(groups.hasOrder(u"lab"_s));
        const Result<Groups> read = Groups::fromJson(groups.toJson());
        QVERIFY(read.has_value());
        QCOMPARE(*read, groups);
        QCOMPARE(read->stepOf(one), (GroupStep{2, 30, false}));
        // The same group with another case is no other group.
        QVERIFY(groups.assign(one, u"LAB"_s).has_value());
        QCOMPARE(groups.stepOf(one).position, 2);
        QVERIFY(groups.rename(u"lab"_s, u"net"_s).has_value());
        QCOMPARE(groups.stepOf(one).position, 2);
        QVERIFY(groups.assign(one, u"other"_s).has_value());
        QCOMPARE(groups.stepOf(one), GroupStep());
        QVERIFY(groups.dissolve(u"net"_s).has_value());
        QCOMPARE(groups.stepOf(two), GroupStep());

        const auto file = [&one](const QString &key, int value) {
            const QString vm = one.toString(QUuid::WithoutBraces);
            return QJsonDocument(QJsonObject{{u"version"_s, 1},
                                             {u"groups"_s, QJsonObject{{u"a"_s, QJsonArray{vm}}}},
                                             {u"steps"_s, QJsonObject{{vm, QJsonObject{{key, value}}}}}})
                .toJson();
        };
        QVERIFY(Groups::fromJson(file(u"position"_s, 3)).has_value());
        QVERIFY(!Groups::fromJson(file(u"position"_s, -3)).has_value());
        QVERIFY(!Groups::fromJson(file(u"waitSec"_s, 100000)).has_value());
    }

    void groups()
    {
        Groups groups;
        const QUuid one = QUuid::createUuid();
        const QUuid two = QUuid::createUuid();
        QVERIFY(groups.assign(one, u"Lab & test"_s).has_value());
        // The same group, whatever the case.
        QVERIFY(groups.assign(two, u"LAB & TEST"_s).has_value());
        QCOMPARE(groups.names(), QStringList{u"Lab & test"_s});
        QCOMPARE(groups.groupOf(two), u"Lab & test"_s);
        for (const QString &bad : {u" x"_s, u"a\nb"_s, QString(65, u'a')}) {
            QVERIFY(!groups.assign(one, bad).has_value());
        }
        QVERIFY(groups.assign(two, u"Able"_s).has_value());
        QCOMPARE(groups.names(), (QStringList{u"Able"_s, u"Lab & test"_s}));
        QVERIFY(!groups.rename(u"Able"_s, u"lab & test"_s).has_value());
        QVERIFY(!groups.rename(u"beta"_s, u"gamma"_s).has_value());
        QVERIFY(groups.rename(u"Able"_s, u"ABLE"_s).has_value());
        QCOMPARE(groups.groupOf(two), u"ABLE"_s);
        QCOMPARE(*Groups::fromJson(groups.toJson()), groups);
        QVERIFY(groups.dissolve(u"able"_s).has_value());
        QVERIFY(groups.groupOf(two).isEmpty());
        QVERIFY(groups.assign(one, {}).has_value());
        QCOMPARE(groups, Groups());

        for (const QByteArray bad : {"",
                                     "[]",
                                     R"({"version":2,"groups":{}})",
                                     R"({"version":1,"groups":{"a":"x"}})",
                                     R"({"version":1,"groups":{"a":["x"]}})",
                                     R"({"version":1,"groups":{"a":[],"A":["11111111-2222-4333-8444-555555555555"],"a ":[]}})"}) {
            QVERIFY2(!Groups::fromJson(bad).has_value(), bad.constData());
        }
    }
};

QTEST_GUILESS_MAIN(RegistryTest)

#include "registrytest.moc"
