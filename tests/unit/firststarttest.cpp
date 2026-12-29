// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// What cloud-init gets at the first start of a guest (CIN-1 to CIN-3).

#include "testsupport.h"

#include "config/vmstore.h"
#include "registry/registry.h"
#include "unattended/cloudinit.h"
#include "unattended/firststart.h"
#include "unattended/passwordhash.h"
#include "util/fileio.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

using namespace PlasmaVm;
using namespace Qt::StringLiterals;

namespace
{

const QString Key = u"ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIEXAMPLEEXAMPLEEXAMPLEEXAMPLEEXAMPLEEXAM sample@example.org"_s;

} // namespace

class FirstStartTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void passwordHash()
    {
        const Result<QString> one = PasswordHash::make(u"sample p\u00e4ssword"_s);
        const Result<QString> two = PasswordHash::make(u"sample p\u00e4ssword"_s);
        QVERIFY2(one.has_value(), qPrintable(one ? QString() : one.error().fullText()));
        QVERIFY(PasswordHash::isHash(*one));
        QVERIFY(two.has_value() && *one != *two);
        QVERIFY(!PasswordHash::make({}).has_value());
        QVERIFY(!PasswordHash::make(u"two\nlines"_s).has_value());
        QVERIFY(!PasswordHash::isHash(u"sample"_s) && !PasswordHash::isHash(*one + u"\n"_s));
    }

    void checks()
    {
        const QString hash = u"$6$abcdefgh$"_s + QString(86, u'a');
        FirstStartData good;
        good.hostName = u"server-1.example.org"_s;
        good.userName = u"admin_1"_s;
        good.passwordHash = hash;
        good.sshKeys = {Key};
        good.address = u"192.0.2.5/24"_s;
        good.gateway = u"192.0.2.1"_s;
        good.dnsServers = {u"192.0.2.2"_s, u"2001:db8::1"_s};
        good.ownConfig = "#cloud-config\npackages: [htop]\n";
        QVERIFY2(good.check().has_value(), qPrintable(good.check() ? QString() : good.check().error().message));
        QVERIFY(!FirstStartData{}.check().has_value());
        const auto refused = [&good](auto change) {
            FirstStartData data = good;
            change(data);
            return !data.check().has_value();
        };
        QVERIFY(refused([](FirstStartData &data) {
            data.hostName = u"-bad"_s;
        }));
        QVERIFY(refused([](FirstStartData &data) {
            data.hostName = u"a\nb"_s;
        }));
        QVERIFY(refused([](FirstStartData &data) {
            data.userName = u"root"_s;
        }));
        QVERIFY(refused([](FirstStartData &data) {
            data.userName = u"With Space"_s;
        }));
        QVERIFY(refused([](FirstStartData &data) {
            data.userName.clear();
        }));
        QVERIFY(refused([](FirstStartData &data) {
            data.passwordHash = u"plain"_s;
        }));
        QVERIFY(refused([](FirstStartData &data) {
            data.passwordHash.clear();
            data.sshKeys.clear();
        }));
        QVERIFY(refused([](FirstStartData &data) {
            data.sshKeys.append(u"no key"_s);
        }));
        for (const QString &address :
             {u"192.0.2.5"_s, u"192.0.2.5/33"_s, u"10.1/8"_s, u"127.0.0.1/8"_s, u"fe80::1%eth0/64"_s, u"192.0.2.5/24/1"_s, u"x/24"_s}) {
            QVERIFY2(refused([&address](FirstStartData &data) {
                         data.address = address;
                     }),
                     qPrintable(address));
        }
        QVERIFY(refused([](FirstStartData &data) {
            data.gateway = u"2001:db8::1"_s;
        }));
        QVERIFY(refused([](FirstStartData &data) {
            data.address.clear();
        }));
        QVERIFY(refused([](FirstStartData &data) {
            data.dnsServers.append(u"dns"_s);
        }));
    }

    void ownConfiguration()
    {
        for (const QByteArray &good : {
                 QByteArray("#cloud-config\n"),
                 QByteArray("#cloud-config\n---\n# text\npackages:\n- a\n- b\nruncmd:\n  - [ls, -l]\n\"quoted key\": 1\nflag: true\n"),
                 QByteArray("#cloud-config\nwrite_files:\n  - path: /x\n    content: |\n      anything: here\n      \tand a tab\nlast: 1\r\n"),
                 QByteArray("#cloud-config\ntext: |\n  one\n\n  two: : :\nmap: {\n  a: 1\n}\n"),
                 QByteArray("#!/bin/sh\n\techo\n"),
                 QByteArray("## template: jinja\n#cloud-config\n"),
             }) {
            const Status valid = CloudInit::checkOwn(good);
            QVERIFY2(valid.has_value(), qPrintable(valid ? QString() : valid.error().message + u"\n"_s + QString::fromUtf8(good)));
        }
        for (const QByteArray &bad : {
                 QByteArray(),
                 QByteArray("packages: [a]\n"),
                 QByteArray("#cloud-config and more\n"),
                 QByteArray("#cloud-config\n\tpackages: a\n"),
                 QByteArray("#cloud-config\n  \tpackages: a\n"),
                 QByteArray("#cloud-config\npackages\n"),
                 QByteArray("#cloud-config\n- a\n"),
                 QByteArray("#cloud-config\na: 1\n- b\n"),
                 QByteArray("#cloud-config\na: 1\nb: 2\na: 3\n"),
                 QByteArray("#cloud-config\na: \x01\n"),
                 QByteArray("#cloud-config\na: \xff\n"),
                 QByteArray("#cloud-config\n#" + QByteArray(CloudInit::MaxOwnBytes, 'x')),
             }) {
            QVERIFY2(!CloudInit::checkOwn(bad).has_value(), bad.left(60).constData());
        }
    }

    void keys()
    {
        QCOMPARE(CloudInit::keysFrom("# mine\n\n" + Key.toUtf8() + "\r\n" + Key.toUtf8() + "\n").value(), QStringList{Key});
        const Result<QStringList> own = CloudInit::keysFrom("-----BEGIN OPENSSH PRIVATE KEY-----\nabc\n");
        QVERIFY(!own.has_value() && own.error().message.contains(u".pub"_s));
        QVERIFY(!CloudInit::keysFrom("command=\"x\" " + Key.toUtf8()).has_value());
        QVERIFY(!CloudInit::keysFrom({}).has_value());
        QCOMPARE(CloudInit::hostNameFor(u"My_Web server.1-"_s), u"my-web-server-1"_s);
        QCOMPARE(CloudInit::hostNameFor(u"___"_s), u"guest"_s);
    }

    void files()
    {
        FirstStartData data;
        data.hostName = u"web.example.org"_s;
        data.userName = u"sample"_s;
        data.sshKeys = {Key};
        data.address = u"2001:db8::5/64"_s;
        data.gateway = u"2001:db8::1"_s;
        const QJsonObject meta = QJsonDocument::fromJson(CloudInit::metaData(data, u"one"_s)).object();
        QCOMPARE(meta.value(u"instance-id"_s).toString(), u"one"_s);
        const QByteArray text = CloudInit::userData(data);
        QVERIFY(text.startsWith("#cloud-config\n{"));
        const QJsonObject user = QJsonDocument::fromJson(text.sliced(14)).object();
        QCOMPARE(user.value(u"hostname"_s).toString(), u"web"_s);
        QCOMPARE(user.value(u"fqdn"_s).toString(), u"web.example.org"_s);
        QCOMPARE(user.value(u"ssh_pwauth"_s).toBool(true), false);
        const QJsonObject account = user.value(u"users"_s).toArray().at(0).toObject();
        QVERIFY(account.value(u"lock_passwd"_s).toBool() && !account.contains(u"passwd"_s));
        const QJsonObject card = QJsonDocument::fromJson(CloudInit::networkConfig(data, u"52:54:00:AA:00:01"_s))
                                     .object()
                                     .value(u"ethernets"_s)
                                     .toObject()
                                     .value(u"card0"_s)
                                     .toObject();
        QCOMPARE(card.value(u"match"_s).toObject().value(u"macaddress"_s).toString(), u"52:54:00:aa:00:01"_s);
        QCOMPARE(card.value(u"routes"_s).toArray().at(0).toObject().value(u"to"_s).toString(), u"::/0"_s);

        data.ownConfig = "#!/bin/sh\ntouch /x\n";
        const QByteArray both = CloudInit::userData(data);
        QVERIFY(both.startsWith("Content-Type: multipart/mixed;"));
        QVERIFY(both.contains("text/x-shellscript") && both.contains(data.ownConfig.toBase64()));
        FirstStartData only;
        only.ownConfig = data.ownConfig;
        QCOMPARE(CloudInit::userData(only), only.ownConfig);
        QVERIFY(!CloudInit::disc(data, u"one"_s, {}).has_value());
        const Result<QByteArray> disc = CloudInit::disc(data, u"one"_s, u"52:54:00:aa:00:01"_s);
        QVERIFY(disc.has_value() && disc->contains("CIDATA"));
    }

    // CIN-2: in and out of a VM that is off.
    void discOfAVm()
    {
        const QTemporaryDir home;
        const QString folder = home.filePath(u"vm"_s);
        QVERIFY(QDir().mkpath(folder));
        const VmConfig before = TestSupport::sampleConfig();
        QVERIFY(VmStore::create(folder, before).has_value());
        FirstStartData data;
        data.hostName = u"one"_s;
        VmConfig config = *VmStore::load(folder);
        QVERIFY(FirstStart::prepare(folder, config, data).has_value());
        QVERIFY(VmStore::save(folder, config).has_value());
        QCOMPARE(config.cdroms.size(), before.cdroms.size() + 1);
        QVERIFY(FirstStart::isPending(folder));
        QVERIFY(!FirstStart::checkTaken(folder, u"x"_s).has_value());
        QCOMPARE(QFile::permissions(folder + u"/first-start.iso"_s) & (QFile::ReadGroup | QFile::ReadOther), QFile::Permissions());
        // Another one takes the place of the first.
        config = *VmStore::load(folder);
        QVERIFY(FirstStart::prepare(folder, config, data).has_value());
        QVERIFY(VmStore::save(folder, config).has_value());
        QCOMPARE(config.cdroms.size(), before.cdroms.size() + 1);

        const QTemporaryDir runtime;
        const auto began = [&runtime](qint64 secondsAgo) {
            return writeFileAtomic(runtime.filePath(u"first-start-began"_s), QByteArray::number(QDateTime::currentSecsSinceEpoch() - secondsAgo)).has_value();
        };
        FirstStart::ended(folder, runtime.path());
        QVERIFY(FirstStart::isPending(folder));
        QVERIFY(began(5));
        FirstStart::ended(folder, runtime.path());
        QVERIFY(FirstStart::isPending(folder));
        QVERIFY(began(100));
        FirstStart::ended(folder, runtime.path());
        QVERIFY(!FirstStart::isPending(folder));
        QVERIFY(!QFileInfo::exists(folder + u"/first-start.iso"_s) && !QFileInfo::exists(folder + u"/first-start.json"_s));
        QCOMPARE(VmStore::load(folder)->cdroms, before.cdroms);
    }
};

QTEST_GUILESS_MAIN(FirstStartTest)

#include "firststarttest.moc"
