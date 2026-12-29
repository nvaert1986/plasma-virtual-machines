// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "inventedmedia.h"
#include "unattended/answerfile.h"
#include "unattended/isowriter.h"
#include "unattended/linuxanswers.h"
#include "unattended/udfimage.h"
#include "unattended/unattendedinstall.h"
#include "unattended/windowsmedia.h"
#include "util/fileio.h"

#include <QBuffer>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QProcess>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeZone>
#include <QXmlStreamReader>
#include <QtEndian>

#include <algorithm>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;

namespace
{

Result<QList<WindowsEdition>> readData(QByteArray data)
{
    QBuffer buffer(&data);
    return buffer.open(QIODevice::ReadOnly) ? WindowsMedia::read(&buffer) : fail(ErrorCode::Io, u"buffer"_s);
}

/// The files of an ISO file by their long names, found the way Windows does.
QHash<QString, QByteArray> filesOf(const QByteArray &image)
{
    constexpr qsizetype Sector = 2048;
    QHash<QString, QByteArray> files;
    for (qsizetype place = 16 * Sector; place + Sector <= image.size() && image.at(place) != '\xff'; place += Sector) {
        if (image.at(place) != 2 || image.mid(place + 1, 5) != "CD001") {
            continue;
        }
        const qsizetype root = qFromLittleEndian<quint32>(image.constData() + place + 156 + 2) * Sector;
        for (qsizetype at = root; image.at(at) != 0; at += quint8(image.at(at))) {
            const QByteArray raw = image.mid(at + 33, quint8(image.at(at + 32)));
            QString name;
            for (qsizetype i = 0; i + 1 < raw.size(); i += 2) {
                name += QChar(qFromBigEndian<quint16>(raw.constData() + i));
            }
            if (!name.isEmpty()) {
                files.insert(
                    name,
                    image.mid(qFromLittleEndian<quint32>(image.constData() + at + 2) * Sector, qFromLittleEndian<quint32>(image.constData() + at + 10)));
            }
        }
    }
    return files;
}

/// The text of the element at a path, such as `windowsPE/Microsoft-Windows-Setup/UserData/FullName`. Passes and components go by their name.
QStringList valuesAt(const QByteArray &xml, const QString &path)
{
    QStringList values;
    QStringList now;
    QXmlStreamReader reader(xml);
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement()) {
            const QXmlStreamAttributes attributes = reader.attributes();
            now.append(attributes.hasAttribute(u"pass"_s)    ? attributes.value(u"pass"_s).toString()
                           : reader.name() == u"component"_s ? attributes.value(u"name"_s).toString()
                                                             : reader.name().toString());
        } else if (reader.isEndElement()) {
            now.removeLast();
        } else if (reader.isCharacters() && !reader.isWhitespace() && now.mid(1).join(u'/') == path) {
            values.append(reader.text().toString());
        }
    }
    return reader.hasError() ? QStringList{reader.errorString()} : values;
}

WindowsAnswers answers()
{
    return {.edition =
                {.name = u"Windows 11 Pro"_s, .displayName = u"Windows 11 Pro"_s, .build = 26100, .language = u"en-GB"_s, .isServer = false, .is64Bit = true},
            .computerName = u"TEST-PC"_s,
            .userName = u"tester"_s,
            .password = u"p<a>&\"ss' 1"_s,
            .keyboard = u"0409:00020409"_s,
            .region = u"nl-NL"_s,
            .timeZone = u"W. Europe Standard Time"_s,
            .productKey = {},
            .ownScript = {}};
}

} // namespace

class UnattendedTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    /// UNA-7.
    void writesDiscs()
    {
        const QDateTime time(QDate(2026, 12, 27), QTime(12, 0), QTimeZone::UTC);
        const QByteArray large(5000, 'x');
        const Result<QByteArray> image =
            IsoWriter::make(u"TEST_DISC"_s, {{u"Autounattend.xml"_s, "<a/>"}, {u"empty"_s, {}}, {u"b-long.name.ps1"_s, large}}, time);
        QVERIFY(image.has_value());
        QCOMPARE(image->size() % 2048, 0);
        QCOMPARE(filesOf(*image), (QHash<QString, QByteArray>{{u"Autounattend.xml;1"_s, "<a/>"}, {u"empty;1"_s, {}}, {u"b-long.name.ps1;1"_s, large}}));
        QCOMPARE(qsizetype(qFromLittleEndian<quint32>(image->constData() + (16 * 2048) + 80)) * 2048, image->size());

        QVERIFY(!IsoWriter::make(u"with spaces"_s, {}, time));
        for (const QString &name : {u"/b"_s, u"a//b"_s, u"../b"_s, u"a/.."_s, u"longerthansixteen/b"_s, u"a/b/c/d/e"_s, u"a/"_s}) {
            QVERIFY2(!IsoWriter::make(u"X"_s, {{name, {}}}, time), qPrintable(name));
        }
        // A name for a folder and for a file, and one folder with two names.
        QVERIFY(!IsoWriter::make(u"X"_s, {{u"a/b"_s, {}}, {u"A"_s, {}}}, time));
        QVERIFY(!IsoWriter::make(u"X"_s, {{u"a/b"_s, {}}, {u"A/c"_s, {}}}, time));
        QVERIFY(!IsoWriter::make(u"X"_s, {{u".."_s, {}}}, time));
        QVERIFY(!IsoWriter::make(u"X"_s, {{u"a"_s, {}}, {u"A"_s, {}}}, time));
        QVERIFY(!IsoWriter::make(u"X"_s, {{QString(61, u'a'), {}}}, time));
        QList<IsoWriter::File> many;
        for (int i = 0; i < IsoWriter::MaxFiles; ++i) {
            many.append({QString(IsoWriter::MaxNameSize - 2, u'n') + QString::number(i + 10), {}});
        }
        const Result<QByteArray> full = IsoWriter::make(u"X"_s, many, time);
        QVERIFY(!full || filesOf(*full).size() == many.size());
    }

    /// UNL-1: read by another program, and by the reader of the application.
    void writesFoldersAndABootImage()
    {
        const QTemporaryDir files;
        const QString path = files.filePath(u"x.iso"_s);
        const QByteArray boot(5000, 'b');
        const Result<QByteArray> image = IsoWriter::make(u"X"_s,
                                                         {{u"EFI/debian/grub.cfg"_s, "menu"}, {u"EFI/other.txt"_s, "other"}, {u"root.txt"_s, "root"}},
                                                         QDateTime(QDate(2026, 12, 28), QTime(12, 0), QTimeZone::UTC),
                                                         boot);
        QVERIFY(image.has_value() && writeFileAtomic(path, *image).has_value());
        const QString program = QStandardPaths::findExecutable(u"bsdtar"_s);
        if (program.isEmpty()) {
            QSKIP("bsdtar is not installed");
        }
        for (const auto &[name, content] : {std::pair{u"EFI/debian/grub.cfg"_s, "menu"_ba}, {u"EFI/other.txt"_s, "other"_ba}, {u"root.txt"_s, "root"_ba}}) {
            QProcess reader;
            reader.start(program, {u"-xOf"_s, path, name});
            QVERIFY(reader.waitForFinished());
            QCOMPARE(reader.readAllStandardOutput(), content);
        }
    }

    /// UNL-1: only installers that can work without questions.
    void recognisesLinux()
    {
        const auto labelled = [](const QByteArray &label, bool boot) {
            QByteArray image = *IsoWriter::make(u"X"_s, {{u"a"_s, "a"}}, QDateTime::currentDateTimeUtc(), boot ? QByteArray(3000, 'b') : QByteArray());
            image.replace((16 * 2048) + 40, 32, label.leftJustified(32, ' '));
            QBuffer buffer(&image);
            return buffer.open(QIODevice::ReadOnly) ? LinuxMedia::read(&buffer) : fail(ErrorCode::Io, QString());
        };
        const Result<LinuxMedium> debian = labelled("Debian 13.8.0 amd64 n", true);
        QVERIFY(debian.has_value());
        QCOMPARE(debian->name, u"Debian 13.8.0"_s);
        QCOMPARE(debian->bootImage, QByteArray(3000, 'b').leftJustified(3072, '\0'));
        const Result<LinuxMedium> fedora = labelled("Fedora-E-dvd-x86_64-45", false);
        QVERIFY(fedora.has_value() && fedora->family == LinuxMedium::Family::Fedora);
        QCOMPARE(fedora->name, u"Fedora 45"_s);
        QVERIFY(!labelled("Debian 13.8.0 amd64 n", false));
        for (const char *other : {"d-live 13.8.0 kd amd64", "Debian 13.8.0 arm64 n", "Fedora-WS-Live-45", "Ubuntu 26.04", ""}) {
            QVERIFY2(!labelled(other, true), other);
        }
    }

    /// UNL-1, UNL-2.
    void answersOfLinux()
    {
        LinuxAnswers answers;
        answers.hostName = u"invented.example.org"_s;
        answers.userName = u"tester"_s;
        answers.passwordHash = u"$6$abcdefgh$"_s + QString(86, u'a');
        answers.language = u"nl_BE"_s;
        answers.keyboard = u"us(intl)"_s;
        answers.timeZone = u"Europe/Brussels"_s;
        answers.desktop = LinuxAnswers::Desktop::Plasma;
        QVERIFY(answers.check());
        const QByteArray preseed = LinuxInstall::preseed(answers);
        for (const QByteArray &line : {"debian-installer/locale string nl_BE.UTF-8"_ba,
                                       "xkb-keymap select us\n"_ba,
                                       "XKBVARIANT=\"intl\""_ba,
                                       "get_domain string example.org\n"_ba,
                                       "first multiselect standard, desktop, kde-desktop\n"_ba,
                                       QByteArray("user-password-crypted password " + answers.passwordHash.toLatin1())}) {
            QVERIFY2(preseed.contains(line), line.constData());
        }
        const QByteArray kickstart = LinuxInstall::kickstart(answers);
        for (const QByteArray &line : {"lang nl_BE.UTF-8\n"_ba,
                                       "--xlayouts='us (intl)'\n"_ba,
                                       "timezone Europe/Brussels --utc\n"_ba,
                                       "@^kde-desktop-environment\n"_ba,
                                       "--name=tester "_ba}) {
            QVERIFY2(kickstart.contains(line), line.constData());
        }
        // Nothing that could be a line of its own.
        const auto refused = [&answers](auto change) {
            LinuxAnswers other = answers;
            change(other);
            return !other.check().has_value();
        };
        QVERIFY(refused([](LinuxAnswers &one) {
            one.keyboard = u"us\nrootpw x"_s;
        }));
        QVERIFY(refused([](LinuxAnswers &one) {
            one.keyboard = u"us(a'b)"_s;
        }));
        QVERIFY(refused([](LinuxAnswers &one) {
            one.language = u"xx_XX"_s;
        }));
        QVERIFY(refused([](LinuxAnswers &one) {
            one.timeZone = u"Europe/Nowhere"_s;
        }));
        QVERIFY(refused([](LinuxAnswers &one) {
            one.userName = u"root"_s;
        }));
        QVERIFY(refused([](LinuxAnswers &one) {
            one.passwordHash.clear();
        }));
        QVERIFY(refused([](LinuxAnswers &one) {
            one.hostName.clear();
        }));

        // The installer of Fedora has a guest agent too.
        const auto places = [](const QStringList &names) {
            QJsonArray list;
            for (const QString &name : names) {
                list.append(QJsonObject{{u"mountpoint"_s, name}});
            }
            return UnattendedInstall::isInstalledLinux(list);
        };
        QVERIFY(places({u"/"_s, u"/boot/efi"_s}));
        QVERIFY(!places({u"/"_s, u"/mnt/sysimage/boot"_s, u"/mnt/sysimage/boot/efi"_s, u"/run/install/repo"_s}));
    }

    /// UNA-3, UNA-5.
    void writesAnswers()
    {
        const WindowsAnswers given = answers();
        QVERIFY(given.check());
        const AnswerFile::Machine modern{.uefi = true, .disk = DiskBus::VirtioScsi, .nic = NicModel::VirtioNet, .driversCd = true};
        const QByteArray xml = AnswerFile::xml(given, modern);
        const QString setup = u"windowsPE/Microsoft-Windows-Setup/"_s;
        const QString shell = u"oobeSystem/Microsoft-Windows-Shell-Setup/"_s;
        QCOMPARE(valuesAt(xml, setup + u"ImageInstall/OSImage/InstallFrom/MetaData/Value"_s), QStringList{u"Windows 11 Pro"_s});
        QCOMPARE(valuesAt(xml, setup + u"ImageInstall/OSImage/InstallTo/PartitionID"_s), QStringList{u"3"_s});
        QCOMPARE(valuesAt(xml, setup + u"DiskConfiguration/Disk/CreatePartitions/CreatePartition/Type"_s), (QStringList{u"EFI"_s, u"MSR"_s, u"Primary"_s}));
        QCOMPARE(valuesAt(xml, setup + u"UserData/ProductKey/Key"_s), QStringList());
        QCOMPARE(valuesAt(xml, u"specialize/Microsoft-Windows-Shell-Setup/ComputerName"_s), QStringList{u"TEST-PC"_s});
        QCOMPARE(valuesAt(xml, u"specialize/Microsoft-Windows-Shell-Setup/TimeZone"_s), QStringList{u"W. Europe Standard Time"_s});
        const QString clock = u"specialize/Microsoft-Windows-Deployment/RunSynchronous/RunSynchronousCommand/Path"_s;
        // The first start of a client waits for no network, and its cards are on again before the own script.
        const auto turnsOff = [](const QStringList &commands) {
            return !commands.filter(u"Disable-NetAdapter"_s).isEmpty();
        };
        QCOMPARE(valuesAt(xml, clock).size(), 1);
        QVERIFY(turnsOff(valuesAt(xml, clock)));
        WindowsAnswers withScript = given;
        withScript.ownScript = "Get-Date\r\n";
        const QByteArray script = AnswerFile::script(withScript, modern);
        QVERIFY(script.contains("Enable-NetAdapter") && script.indexOf("Enable-NetAdapter") < script.indexOf("own.ps1"));
        AnswerFile::Machine onUtc = modern;
        onUtc.utcClock = true;
        QVERIFY(valuesAt(AnswerFile::xml(given, onUtc), clock).value(0).contains(u"RealTimeIsUniversal"_s));
        QCOMPARE(valuesAt(AnswerFile::xml(given, onUtc), u"specialize/Microsoft-Windows-Deployment/RunSynchronous/RunSynchronousCommand/Order"_s),
                 (QStringList{u"1"_s, u"2"_s}));
        QCOMPARE(valuesAt(xml, u"oobeSystem/Microsoft-Windows-International-Core/UserLocale"_s), QStringList{u"nl-NL"_s});
        QCOMPARE(valuesAt(xml, u"oobeSystem/Microsoft-Windows-International-Core/UILanguage"_s), QStringList{u"en-GB"_s});
        QCOMPARE(valuesAt(xml, shell + u"UserAccounts/LocalAccounts/LocalAccount/Password/Value"_s), QStringList{given.password});
        QCOMPARE(valuesAt(xml, shell + u"AutoLogon/Password/Value"_s), QStringList{given.password});
        const QStringList drivers = valuesAt(xml, u"windowsPE/Microsoft-Windows-PnpCustomizationsWinPE/DriverPaths/PathAndCredentials/Path"_s);
        QCOMPARE(drivers.size(), 10);
        QVERIFY(drivers.contains(u"E:\\vioscsi\\w11\\amd64"_s) && drivers.contains(u"E:\\NetKVM\\w11\\amd64"_s));

        // A legacy BIOS starts from the active partition, and a SATA disk needs no driver.
        const QByteArray legacy = AnswerFile::xml(given, {.uefi = false, .disk = DiskBus::Sata, .nic = NicModel::E1000e, .driversCd = true});
        QCOMPARE(valuesAt(legacy, setup + u"DiskConfiguration/Disk/CreatePartitions/CreatePartition/Type"_s), QStringList{u"Primary"_s});
        QCOMPARE(valuesAt(legacy, setup + u"DiskConfiguration/Disk/ModifyPartitions/ModifyPartition/Active"_s), QStringList{u"true"_s});
        QVERIFY(!legacy.contains("DriverPaths"));

        // A server has an Administrator of its own.
        WindowsAnswers server = given;
        server.edition.isServer = true;
        server.password = u"Secret-12"_s;
        server.userName = u"Administrator"_s;
        QVERIFY(server.check());
        const QByteArray serverXml = AnswerFile::xml(server, modern);
        QCOMPARE(valuesAt(serverXml, shell + u"UserAccounts/AdministratorPassword/Value"_s), QStringList{u"Secret-12"_s});
        QVERIFY(!serverXml.contains("LocalAccounts"));
        QVERIFY(!turnsOff(valuesAt(serverXml, clock)) && !AnswerFile::script(server, modern).contains("Enable-NetAdapter"));

        // UNA-13.
        WindowsAnswers secret = given;
        secret.password = u"Very-Secret-1"_s;
        secret.productKey = u"AAAAA-BBBBB-CCCCC-DDDDD-EEEEE"_s;
        const Result<QByteArray> shown = AnswerFile::disc(secret, modern, true);
        QVERIFY(shown && !shown->contains("Very-Secret-1") && !shown->contains("AAAAA-BBBBB"));
        const Result<QByteArray> real = AnswerFile::disc(secret, modern);
        QVERIFY(real && real->contains("Very-Secret-1") && real->contains("AAAAA-BBBBB"));
    }

    /// UNA-10. The file can come with a folder of somebody else.
    void readsTheState()
    {
        const UnattendedState state{.system = u"Windows 11 Pro"_s, .reportsReady = true, .cdroms = {u"cd0"_s, u"cd2"_s}, .isReady = false};
        const Result<UnattendedState> read = UnattendedState::fromJson(state.toJson());
        QVERIFY(read.has_value());
        QCOMPARE(*read, state);
        for (const QByteArray &data : {QByteArray(),
                                       QByteArray("[]"),
                                       QByteArray(R"({"formatVersion":2,"system":"a","cdroms":["cd0"]})"),
                                       QByteArray(R"({"formatVersion":1,"system":"a","cdroms":["../x"]})"),
                                       QByteArray(R"({"formatVersion":1,"cdroms":["cd0"]})")}) {
            QVERIFY2(!UnattendedState::fromJson(data), data.constData());
        }
        const Result<UnattendedState> odd = UnattendedState::fromJson(R"({"formatVersion":1,"system":"a\u0007b","cdroms":["cd0","disk0",7]})");
        QVERIFY(odd.has_value());
        QCOMPARE(odd->system, u"ab"_s);
        QCOMPARE(odd->cdroms, QStringList{u"cd0"_s});
    }

    /// UNA-5: when the key is no longer needed.
    void countsWhatTheInstallerReads()
    {
        const auto device = [](double read, double written) {
            return QJsonObject{{u"stats"_s, QJsonObject{{u"rd_bytes"_s, read}, {u"wr_bytes"_s, written}}}};
        };
        QCOMPARE(UnattendedInstall::usedBytes({}), 0);
        QCOMPARE(UnattendedInstall::usedBytes({device(1000, 20), device(3, 0), QJsonValue(5)}), 1023);
        QVERIFY(UnattendedInstall::usedBytes({device(-5, 0)}) == 0);
        QVERIFY(UnattendedInstall::usedBytes({device(1e300, 0)}) > UnattendedInstall::StartedBytes);
    }

    /// UNA-4.
    void knowsTheConnections()
    {
        for (const DiskBus bus : {DiskBus::Sata, DiskBus::Nvme, DiskBus::Ide}) {
            QVERIFY(UnattendedInstall::checkHardware(bus, false));
        }
        for (const DiskBus bus : {DiskBus::VirtioBlk, DiskBus::VirtioScsi}) {
            QVERIFY(!UnattendedInstall::checkHardware(bus, false) && UnattendedInstall::checkHardware(bus, true));
        }
        QVERIFY(!UnattendedInstall::checkHardware(DiskBus::Lsi53c895a, true));
    }

    /// UNA-6, UNA-9.
    void writesTheScript()
    {
        WindowsAnswers given = answers();
        const AnswerFile::Machine machine{.uefi = true, .disk = DiskBus::VirtioScsi, .nic = NicModel::VirtioNet, .driversCd = true};
        QVERIFY(!AnswerFile::script(given, machine).contains("own.ps1"));
        QVERIFY(AnswerFile::script(given, machine).contains("virtio-win-guest-tools.exe"));
        QVERIFY(AnswerFile::script(given, machine).contains("LsaStorePrivateData"));
        QVERIFY(!AnswerFile::script(given, {}).contains("virtio-win-guest-tools.exe"));
        given.ownScript = "Write-Output 'hello'\n";
        const QByteArray script = AnswerFile::script(given, machine);
        QVERIFY(script.indexOf("own.ps1") < script.indexOf("virtio-win-guest-tools.exe"));
        const Result<QByteArray> disc = AnswerFile::disc(given, machine);
        QVERIFY(disc.has_value());
        const QHash<QString, QByteArray> files = filesOf(*disc);
        QCOMPARE(files.value(u"own.ps1;1"_s), given.ownScript);
        QCOMPARE(files.value(u"pvm-setup.ps1;1"_s), script);
        QVERIFY(files.contains(u"Autounattend.xml;1"_s));
        // For a look with other programs.
        if (const QString folder = qEnvironmentVariable("PVM_KEEP_DISC"); !folder.isEmpty()) {
            QFile kept(folder + u"/answers.iso"_s);
            QVERIFY(kept.open(QIODevice::WriteOnly) && kept.write(*disc) == disc->size());
        }
    }

    /// UNA-4: said before anything is made, and not by the installer after half an hour.
    void refusesWrongAnswers()
    {
        const auto refused = [](auto change) {
            WindowsAnswers given = answers();
            change(given);
            return !given.check().has_value();
        };
        for (const QString &name : {u""_s, u"1234"_s, u"a b"_s, u"sixteen-letters-"_s, u"-a"_s, u"a-"_s, u"a\n"_s}) {
            QVERIFY2(refused([&](WindowsAnswers &given) {
                         given.computerName = name;
                     }),
                     qPrintable(name));
        }
        for (const QString &name : {u""_s, u"a/b"_s, u"a@b"_s, u" a"_s, u"a."_s, u"Guest"_s, u"Administrator"_s, u"TEST-pc"_s, QString(21, u'a'), u"a\n"_s}) {
            QVERIFY2(refused([&](WindowsAnswers &given) {
                         given.userName = name;
                     }),
                     qPrintable(name));
        }
        for (const QString &password : {u"short-1A"_s.left(7), u"onlysmallletters"_s, u"small1234"_s}) {
            QVERIFY(refused([&](WindowsAnswers &given) {
                given.edition.isServer = true;
                given.password = password;
            }));
        }
        // The policy of a server looks for the name in the password.
        const auto withName = [&refused](bool server, const QString &password) {
            return refused([&](WindowsAnswers &given) {
                given.edition.isServer = server;
                given.userName = u"Anna de Boer"_s;
                given.password = password;
            });
        };
        QVERIFY(withName(true, u"anna2026!X"_s) && withName(true, u"Zee-bOER-77"_s));
        QVERIFY(!withName(true, u"Zee-de-Zwaan-77"_s) && !withName(false, u"anna2026!X"_s));
        QVERIFY(refused([](WindowsAnswers &given) {
            given.productKey = u"AAAAA-BBBBB"_s;
        }));
        QVERIFY(refused([](WindowsAnswers &given) {
            given.keyboard = u"0409:0000040"_s;
        }));
        QVERIFY(refused([](WindowsAnswers &given) {
            given.timeZone = u"Europe/Amsterdam"_s;
        }));
        QVERIFY(refused([](WindowsAnswers &given) {
            given.edition.is64Bit = false;
        }));
        // An empty password is possible on a computer for one person.
        QVERIFY(!refused([](WindowsAnswers &given) {
            given.password.clear();
        }));
    }

    void proposesRegionalChoices()
    {
        using namespace WindowsRegional;
        QCOMPARE(keyboardFor(u"us(intl)"_s), u"0409:00020409"_s);
        QCOMPARE(keyboardFor(u"de(nodeadkeys)"_s), u"0407:00000407"_s);
        QCOMPARE(keyboardFor(u"xx"_s), u"0409:00000409"_s);
        QCOMPARE(regionFor(u"nl_NL.UTF-8"_s), u"nl-NL"_s);
        QCOMPARE(regionFor(u"C"_s), u"en-US"_s);
        QCOMPARE(timeZoneFor("Europe/Amsterdam"), u"W. Europe Standard Time"_s);
        QCOMPARE(timeZoneFor("Nowhere/Here"), u"UTC"_s);
        QVERIFY(timeZones().size() > 100);
        QVERIFY(std::ranges::contains(timeZones(), u"UTC"_s, &Choice::id));

        QCOMPARE(AnswerFile::computerNameFor(u"Windows 11 (test) of mine"_s), u"Windows-11-test"_s);
        QCOMPARE(AnswerFile::computerNameFor(u"2025"_s), u"PC-2025"_s);
        QCOMPARE(AnswerFile::computerNameFor(u"\u00e9\u00e9"_s), u"PC-"_s.left(2));
    }

    /// UNA-2.
    void readsEditions()
    {
        using namespace InventedMedia;
        const QByteArray text = description(image(u"Windows 11 Pro"_s, u"Windows 11 Pro &amp; more"_s, 26100)
                                            + image(u"Windows Server 2025 SERVERSTANDARD"_s, {}, 26100, 9, u"Server"_s) + u"<OTHER><A/></OTHER>"_s);
        for (const QString &name : {u"install.wim"_s, u"install.esd"_s}) {
            const Result<QList<WindowsEdition>> editions = readData(iso(wim(text), name));
            QVERIFY2(editions.has_value(), qPrintable(editions ? QString() : editions.error().fullText()));
            QCOMPARE(editions->size(), 2);
            QCOMPARE(editions->at(0),
                     (WindowsEdition{.name = u"Windows 11 Pro"_s,
                                     .displayName = u"Windows 11 Pro & more"_s,
                                     .build = 26100,
                                     .language = u"en-GB"_s,
                                     .isServer = false,
                                     .is64Bit = true}));
            // Without a name for people the other one is shown.
            QCOMPARE(editions->at(1).displayName, u"Windows Server 2025 SERVERSTANDARD"_s);
            QVERIFY(editions->at(1).isServer && editions->at(1).isSupported());
        }
    }

    void knowsWhatItCanInstall()
    {
        const auto supported = [](int build, bool server, bool is64Bit = true) {
            return WindowsEdition{.name = u"x"_s, .displayName = {}, .build = build, .language = {}, .isServer = server, .is64Bit = is64Bit}.isSupported();
        };
        QVERIFY(supported(10240, false) && supported(16299, false) && supported(14393, true));
        QVERIFY(!supported(9600, false) && !supported(9600, true) && !supported(19045, false, false));
    }

    void refusesOtherFiles()
    {
        using namespace InventedMedia;
        const QByteArray good = iso(wim(description(image(u"A"_s, u"A"_s, 26100))));
        QVERIFY(readData(good).has_value());
        QCOMPARE(readData({}).error().code, ErrorCode::NotFound);
        QCOMPARE(readData(QByteArray(600 * Sector, '\0')).error().code, ErrorCode::NotFound);
        QCOMPARE(readData(iso(QByteArray(5000, 'x'), u"other.bin"_s)).error().code, ErrorCode::NotFound);
        QVERIFY(!readData(iso(QByteArray(5000, 'x'))).has_value());
        QVERIFY(!readData(good.first(good.size() - Sector)).has_value());
        for (const QString &text : {u""_s, u"<IMAGE><NAME></NAME></IMAGE>"_s, u"<IMAGE>"_s, u"<IMAGE><NAME>a&#10;b</NAME></IMAGE>"_s}) {
            QVERIFY2(!readData(iso(wim(description(text)))).has_value(), qPrintable(text));
        }
        // A size that would take all memory.
        QByteArray huge = wim(description(image(u"A"_s, u"A"_s, 26100)));
        put<quint64>(huge, 72, 0xffffffffffffULL);
        QVERIFY(!readData(iso(huge)).has_value());
        // The language goes into the answers for the installer.
        QByteArray text = description(image(u"A"_s, u"A"_s, 26100).replace(u"en-GB"_s, u"en&lt;x"_s));
        QCOMPARE(WindowsMedia::parseDescription(text)->first().language, QString());
    }

    void survivesDamage()
    {
        using namespace InventedMedia;
        const QByteArray good = iso(wim(description(image(u"A"_s, u"A"_s, 26100))));
        QRandomGenerator random(1);
        for (int i = 0; i < 3000; ++i) {
            QByteArray data = good;
            for (int change = 0; change < 3; ++change) {
                // Where the structures are; the rest is zeros.
                const qsizetype sector = random.bounded(2) == 0 ? 256 + random.bounded(7) : 300 + random.bounded(8);
                data[sector * Sector + random.bounded(random.bounded(2) == 0 ? 220 : int(Sector))] = static_cast<char>(random.bounded(256));
            }
            (void)readData(data);
        }
    }
};

QTEST_GUILESS_MAIN(UnattendedTest)
#include "unattendedtest.moc"
