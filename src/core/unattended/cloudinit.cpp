// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "unattended/cloudinit.h"

#include "unattended/isowriter.h"
#include "unattended/passwordhash.h"

#include <KLocalizedString>

#include <QDateTime>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

Error wrong(const QString &text)
{
    return Error{ErrorCode::Usage, text, {}};
}

bool isHostName(const QString &name)
{
    static const QRegularExpression expression(
        u"^(?=.{1,253}\\z)[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?(?:\\.[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?)*\\z"_s);
    return expression.match(name).hasMatch();
}

bool isUserName(const QString &name)
{
    static const QRegularExpression expression(u"^[a-z_][a-z0-9_-]{0,31}\\z"_s);
    return expression.match(name).hasMatch();
}

bool isPublicKey(const QString &line)
{
    static const QRegularExpression expression(
        u"^(?:ssh-(?:rsa|ed25519|dss)|ecdsa-sha2-nistp(?:256|384|521)|sk-(?:ssh-ed25519|ecdsa-sha2-nistp256)@openssh\\.com) [A-Za-z0-9+/]{40,12000}={0,3}(?: [^\\x00-\\x1f\\x7f]{0,255})?\\z"_s);
    return expression.match(line).hasMatch();
}

bool isPlainAddress(const QString &text)
{
    // Qt also takes short forms such as "10.1", which nobody means.
    const QHostAddress address(text);
    return !address.isNull() && address.scopeId().isEmpty() && (address.protocol() == QAbstractSocket::IPv6Protocol || text.count(u'.') == 3);
}

QByteArray yaml(const QJsonObject &object)
{
    // JSON is YAML too, and leaves no question about quotes.
    return QJsonDocument(object).toJson(QJsonDocument::Indented);
}

/// The type of a part of the configuration, from its first line.
QByteArray mimeTypeOf(const QByteArray &text)
{
    if (text.startsWith("#cloud-config")) {
        return "text/cloud-config";
    }
    if (text.startsWith("#!")) {
        return "text/x-shellscript";
    }
    if (text.startsWith("#include")) {
        return "text/x-include-url";
    }
    if (text.startsWith("#cloud-boothook")) {
        return "text/cloud-boothook";
    }
    if (text.startsWith("## template: jinja")) {
        return "text/jinja2";
    }
    return {};
}

} // namespace

Status FirstStartData::check() const
{
    if (!hostName.isEmpty() && !isHostName(hostName)) {
        return fail(wrong(i18n("\"%1\" cannot be the name of a computer. Use letters, digits and hyphens.", hostName)));
    }
    if (!userName.isEmpty() && !isUserName(userName)) {
        return fail(
            wrong(i18n("\"%1\" cannot be the name of an account. Use small letters, digits, hyphens and underscores, and begin with a letter.", userName)));
    }
    if (userName == "root"_L1) {
        return fail(wrong(i18n("Choose another account than root. It gets the rights to manage the system.")));
    }
    if (userName.isEmpty() && (!passwordHash.isEmpty() || !sshKeys.isEmpty())) {
        return fail(wrong(i18n("Give the name of the account that the password or the key is for.")));
    }
    if (!userName.isEmpty() && passwordHash.isEmpty() && sshKeys.isEmpty()) {
        return fail(wrong(i18n("Give a password or an SSH key. Nobody could log in without one.")));
    }
    if (!passwordHash.isEmpty() && !PasswordHash::isHash(passwordHash)) {
        return fail(wrong(i18n("The password is not in the form that it needs.")));
    }
    if (sshKeys.size() > CloudInit::MaxKeys || !std::ranges::all_of(sshKeys, isPublicKey)) {
        return fail(wrong(i18n("One of the SSH keys is no public key.")));
    }
    if (!address.isEmpty()) {
        bool ok = false;
        const int bits = address.section(u'/', 1).toInt(&ok);
        const QHostAddress host(address.section(u'/', 0, 0));
        const int most = host.protocol() == QAbstractSocket::IPv6Protocol ? 128 : 32;
        if (!ok || bits < 1 || bits > most || address.count(u'/') != 1 || !isPlainAddress(address.section(u'/', 0, 0)) || host.isMulticast()
            || host.isLoopback()) {
            return fail(wrong(i18n("\"%1\" is no address with the size of its network, such as 192.0.2.5/24.", address)));
        }
        if (!gateway.isEmpty() && (!isPlainAddress(gateway) || QHostAddress(gateway).protocol() != host.protocol())) {
            return fail(wrong(i18n("\"%1\" cannot be the gateway of %2.", gateway, address)));
        }
    } else if (!gateway.isEmpty() || !dnsServers.isEmpty()) {
        return fail(wrong(i18n("A gateway and name servers need an address.")));
    }
    if (dnsServers.size() > 5 || !std::ranges::all_of(dnsServers, isPlainAddress)) {
        return fail(wrong(i18n("One of the name servers is no address.")));
    }
    if (!ownConfig.isEmpty()) {
        if (const Status own = CloudInit::checkOwn(ownConfig); !own) {
            return own;
        }
    }
    if (hostName.isEmpty() && userName.isEmpty() && address.isEmpty() && ownConfig.isEmpty()) {
        return fail(wrong(i18n("Nothing is filled in.")));
    }
    return {};
}

namespace CloudInit
{

Status checkOwn(const QByteArray &text)
{
    if (text.size() > MaxOwnBytes) {
        return fail(wrong(i18n("The configuration is too large.")));
    }
    const QString all = QString::fromUtf8(text);
    if (!text.isValidUtf8() || std::ranges::any_of(all, [](QChar character) {
            return character.category() == QChar::Other_Control && character != u'\n' && character != u'\t' && character != u'\r';
        })) {
        return fail(wrong(i18n("The configuration is not a text.")));
    }
    if (mimeTypeOf(text).isEmpty()) {
        return fail(
            wrong(i18n("cloud-init does not know what this is. The first line has to be \"#cloud-config\", or that of a script, such as \"#!/bin/sh\".")));
    }
    if (!text.startsWith("#cloud-config")) {
        return {};
    }
    // Not all of YAML, but the mistakes that make cloud-init leave out everything without a word.
    static const QRegularExpression keyExpression(u"^(?:\"[^\"]+\"|'[^']+'|[A-Za-z_][\\w.-]*)\\s*:(?:\\s|$)"_s);
    static const QRegularExpression blockExpression(u"[:-]\\s*[|>][+-]?[0-9]?\\s*(?:#.*)?$"_s);
    const QStringList lines = all.split(u'\n');
    if (lines.constFirst().trimmed() != "#cloud-config"_L1) {
        return fail(wrong(i18n("The first line has to be \"#cloud-config\" and nothing else.")));
    }
    QSet<QString> keys;
    // The indentation of the line that began a text of several lines, or -1.
    qsizetype blockAt = -1;
    bool isList = false;
    for (qsizetype i = 1; i < lines.size(); ++i) {
        QString line = lines.at(i);
        while (line.endsWith(u'\r') || line.endsWith(u' ')) {
            line.chop(1);
        }
        qsizetype indent = 0;
        while (indent < line.size() && line.at(indent) == u' ') {
            ++indent;
        }
        if (line.isEmpty() || (blockAt >= 0 && indent > blockAt)) {
            continue;
        }
        blockAt = -1;
        if (line.at(indent) == u'#') {
            continue;
        }
        if (line.at(indent) == u'\t') {
            return fail(wrong(i18n("Line %1 begins with a tab. YAML allows only spaces there.", i + 1)));
        }
        if (blockExpression.match(line).hasMatch()) {
            blockAt = indent;
        }
        if (indent > 0) {
            continue;
        }
        if (line == "---"_L1 || line == "..."_L1) {
            continue;
        }
        // A list can stand on the same height as its key.
        if (line.startsWith("- "_L1) || line == "-"_L1) {
            if (!isList) {
                return fail(wrong(i18n("Line %1 belongs to nothing.", i + 1)));
            }
            continue;
        }
        const QRegularExpressionMatch match = keyExpression.match(line);
        // Closes a list or a map between brackets that began on an earlier line.
        const bool isClosing = line.startsWith(u']') || line.startsWith(u'}');
        if (!match.hasMatch() && !isClosing) {
            return fail(wrong(i18n("Line %1 is not of the form \"name: value\".", i + 1)));
        }
        if (isClosing) {
            continue;
        }
        const QString key = line.section(u':', 0, 0).trimmed();
        isList = line.section(u':', 1).section(u" #"_s, 0, 0).trimmed().isEmpty();
        if (keys.contains(key)) {
            return fail(wrong(i18n("\"%1\" is there twice, in line %2 again.", key, i + 1)));
        }
        keys.insert(key);
    }
    return {};
}

Result<QStringList> keysFrom(const QByteArray &text)
{
    if (text.contains("PRIVATE KEY")) {
        return fail(wrong(i18n("This is a private key, which nobody else may have. Choose the file that ends in .pub.")));
    }
    QStringList keys;
    const QStringList lines = QString::fromUtf8(text.left(MaxOwnBytes)).split(u'\n');
    for (const QString &one : lines) {
        const QString line = one.trimmed();
        if (line.isEmpty() || line.startsWith(u'#')) {
            continue;
        }
        if (!isPublicKey(line)) {
            return fail(wrong(i18n("This is no public SSH key: %1", line.left(60))));
        }
        if (!keys.contains(line)) {
            keys.append(line);
        }
    }
    if (keys.isEmpty() || keys.size() > MaxKeys) {
        return fail(wrong(i18n("There must be 1 to %1 public SSH keys.", MaxKeys)));
    }
    return keys;
}

QString hostNameFor(const QString &vmName)
{
    static const QRegularExpression others(u"[^A-Za-z0-9]+"_s);
    QString name = vmName.toLower();
    name.replace(others, u"-"_s);
    name = name.left(63);
    while (name.startsWith(u'-')) {
        name.remove(0, 1);
    }
    while (name.endsWith(u'-')) {
        name.chop(1);
    }
    return name.isEmpty() ? u"guest"_s : name;
}

QByteArray metaData(const FirstStartData &data, const QString &instance)
{
    QJsonObject object{{u"instance-id"_s, instance}};
    if (!data.hostName.isEmpty()) {
        object.insert(u"local-hostname"_s, data.hostName);
    }
    return yaml(object);
}

QByteArray userData(const FirstStartData &data)
{
    QJsonObject object;
    if (!data.hostName.isEmpty()) {
        object.insert(u"hostname"_s, data.hostName.section(u'.', 0, 0));
        object.insert(u"preserve_hostname"_s, false);
        if (data.hostName.contains(u'.')) {
            object.insert(u"fqdn"_s, data.hostName);
            // Otherwise the guest only knows the first part of its own name.
            object.insert(u"manage_etc_hosts"_s, u"localhost"_s);
        }
    }
    if (!data.userName.isEmpty()) {
        QJsonObject user{{u"name"_s, data.userName}, {u"shell"_s, u"/bin/bash"_s}};
        if (data.passwordHash.isEmpty()) {
            // Without a password nothing else could give it the rights.
            user.insert(u"sudo"_s, u"ALL=(ALL) NOPASSWD:ALL"_s);
            user.insert(u"lock_passwd"_s, true);
        } else {
            user.insert(u"sudo"_s, u"ALL=(ALL:ALL) ALL"_s);
            user.insert(u"lock_passwd"_s, false);
            user.insert(u"passwd"_s, data.passwordHash);
        }
        if (!data.sshKeys.isEmpty()) {
            user.insert(u"ssh_authorized_keys"_s, QJsonArray::fromStringList(data.sshKeys));
        }
        // The account of the image itself is not made.
        object.insert(u"users"_s, QJsonArray{user});
        object.insert(u"ssh_pwauth"_s, !data.passwordHash.isEmpty());
    }
    QByteArray own = "#cloud-config\n" + yaml(object);
    if (data.ownConfig.isEmpty()) {
        return own;
    }
    if (object.isEmpty()) {
        return data.ownConfig;
    }
    // Both, one after the other. Base64, so that nothing in them can end a part.
    const QByteArray boundary = "==plasma-vm-first-start==";
    QByteArray all = "Content-Type: multipart/mixed; boundary=\"" + boundary + "\"\nMIME-Version: 1.0\n\n";
    for (const QByteArray &part : {own, data.ownConfig}) {
        const QByteArray encoded = part.toBase64();
        all += "--" + boundary + "\nContent-Type: " + mimeTypeOf(part)
            + "; charset=\"utf-8\"\nMIME-Version: 1.0\nContent-Transfer-Encoding: base64\n"
              // Lists are added to each other instead of only the last one being used.
              "X-Merge-Type: list(append)+dict(recurse_array)+str()\n\n";
        for (qsizetype at = 0; at < encoded.size(); at += 76) {
            all += encoded.sliced(at, std::min<qsizetype>(76, encoded.size() - at)) + '\n';
        }
    }
    return all + "--" + boundary + "--\n";
}

QByteArray networkConfig(const FirstStartData &data, const QString &mac)
{
    if (data.address.isEmpty() || mac.isEmpty()) {
        return {};
    }
    QJsonObject card{{u"match"_s, QJsonObject{{u"macaddress"_s, mac.toLower()}}}, {u"addresses"_s, QJsonArray{data.address}}};
    if (!data.gateway.isEmpty()) {
        const bool isSix = data.gateway.contains(u':');
        card.insert(u"routes"_s, QJsonArray{QJsonObject{{u"to"_s, isSix ? u"::/0"_s : u"0.0.0.0/0"_s}, {u"via"_s, data.gateway}}});
    }
    if (!data.dnsServers.isEmpty()) {
        card.insert(u"nameservers"_s, QJsonObject{{u"addresses"_s, QJsonArray::fromStringList(data.dnsServers)}});
    }
    return yaml({{u"version"_s, 2}, {u"ethernets"_s, QJsonObject{{u"card0"_s, card}}}});
}

Result<QByteArray> disc(const FirstStartData &data, const QString &instance, const QString &mac)
{
    if (const Status valid = data.check(); !valid) {
        return fail(valid.error());
    }
    if (!data.address.isEmpty() && mac.isEmpty()) {
        return fail(wrong(i18n("The virtual machine has no network card to give the address to.")));
    }
    QList<IsoWriter::File> files{{u"meta-data"_s, metaData(data, instance)}, {u"user-data"_s, userData(data)}};
    if (const QByteArray network = networkConfig(data, mac); !network.isEmpty()) {
        files.append({u"network-config"_s, network});
    }
    return IsoWriter::make(QString(DiscLabel), files, QDateTime::currentDateTimeUtc());
}

} // namespace CloudInit

} // namespace PlasmaVm
