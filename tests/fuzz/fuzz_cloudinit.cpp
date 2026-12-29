// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "fuzzcommon.h"
#include "unattended/cloudinit.h"

#include <QJsonDocument>
#include <QJsonObject>

using namespace PlasmaVm;
using namespace Qt::StringLiterals;

/// A file that the user got from somewhere, with configuration for cloud-init or with SSH keys (CIN-3).
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    const QByteArray input = fuzzInput(data, size);
    if (const Result<QStringList> keys = CloudInit::keysFrom(input)) {
        FirstStartData account;
        account.userName = u"sample"_s;
        account.sshKeys = *keys;
        FUZZ_REQUIRE(account.check().has_value());
        // What is in a key stays in its text.
        const QByteArray text = CloudInit::userData(account);
        const QJsonObject read = QJsonDocument::fromJson(text.sliced(text.indexOf('\n') + 1)).object();
        FUZZ_REQUIRE(read.size() == 2 && read.contains("users"_L1) && read.contains("ssh_pwauth"_L1));
    }
    if (CloudInit::checkOwn(input)) {
        FirstStartData own;
        own.hostName = u"sample"_s;
        own.ownConfig = input;
        // Nothing in it can end its part or begin another one.
        const QByteArray text = CloudInit::userData(own);
        FUZZ_REQUIRE(text.count("\n--==plasma-vm-first-start==") == 3);
        FUZZ_REQUIRE(text.count("Content-Type:") == 3);
    }
    const QString name = CloudInit::hostNameFor(QString::fromUtf8(input));
    FirstStartData computer;
    computer.hostName = name;
    FUZZ_REQUIRE(computer.check().has_value());
    return 0;
}
