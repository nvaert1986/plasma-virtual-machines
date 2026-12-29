// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "unattended/passwordhash.h"

#include <KLocalizedString>

#include <QRegularExpression>

#include <crypt.h>
#include <cstring>

#include <array>
#include <memory>

using namespace Qt::StringLiterals;

namespace PlasmaVm::PasswordHash
{

namespace
{

/// More than the usual 5000: the hash is in a file, and a login takes a tenth of a second all the same.
constexpr unsigned long Rounds = 200'000;

} // namespace

Result<QString> make(const QString &password)
{
    QByteArray text = password.toUtf8();
    if (text.isEmpty() || text.size() > MaxPasswordLength || text.contains('\n') || text.contains('\0')) {
        return fail(ErrorCode::Usage, i18n("The password must have 1 to %1 bytes, in one line.", MaxPasswordLength));
    }
    // It is large, and has the password in it for a moment.
    const auto data = std::make_unique<crypt_data>();
    std::array<char, CRYPT_GENSALT_OUTPUT_SIZE> salt{};
    const char *hash = nullptr;
    if (crypt_gensalt_rn("$6$", Rounds, nullptr, 0, salt.data(), static_cast<int>(salt.size())) != nullptr) {
        hash = crypt_rn(text.constData(), salt.data(), data.get(), static_cast<int>(sizeof(crypt_data)));
    }
    QString result = QString::fromLatin1(hash);
    explicit_bzero(data.get(), sizeof(crypt_data));
    text.fill('\0');
    if (!isHash(result)) {
        return fail(ErrorCode::Failure, i18n("The password cannot be changed into a hash on this computer."));
    }
    return result;
}

bool isHash(const QString &text)
{
    static const QRegularExpression expression(uR"(^\$6\$(?:rounds=[0-9]{4,9}\$)?[./0-9A-Za-z]{1,16}\$[./0-9A-Za-z]{86}\z)"_s);
    return expression.match(text).hasMatch();
}

} // namespace PlasmaVm::PasswordHash
