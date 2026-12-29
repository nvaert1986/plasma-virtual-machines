// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "storage/diskkey.h"

#include "util/secretfile.h"

#include <KLocalizedString>

#include <QList>

#include <algorithm>

namespace PlasmaVm
{

namespace
{

QList<QByteArray> &keys()
{
    thread_local QList<QByteArray> list;
    return list;
}

struct Kept {
    QUuid vm;
    std::optional<QByteArray> key;
};

Kept &kept()
{
    thread_local Kept one;
    return one;
}

DiskKey::Asker &theAsker()
{
    static DiskKey::Asker asker;
    return asker;
}

/// The same letters give the same bytes, whatever keyboard made them.
QByteArray encoded(const QString &password)
{
    return password.normalized(QString::NormalizationForm_C).toUtf8();
}

} // namespace

Status DiskKey::checkNew(const QString &password)
{
    if (password.size() < MinCharacters) {
        return fail(ErrorCode::Usage, i18n("The password must have at least %1 characters.", MinCharacters));
    }
    const bool hasControl = std::ranges::any_of(password, [](QChar c) {
        return c.category() == QChar::Other_Control;
    });
    if (password.size() > MaxCharacters || encoded(password).size() > SecretFile::MaxBytes || hasControl || !password.isValidUtf16()) {
        return fail(ErrorCode::Usage, i18n("The password must have at most %1 characters, without line breaks.", MaxCharacters));
    }
    return {};
}

std::optional<QByteArray> DiskKey::current()
{
    return keys().isEmpty() ? kept().key : std::optional(keys().constLast());
}

Result<QByteArray> DiskKey::needed()
{
    if (const std::optional<QByteArray> key = current()) {
        return *key;
    }
    return fail(ErrorCode::Password, i18n("The disks of this virtual machine are encrypted, and this needs their password."));
}

void DiskKey::setAsker(Asker asker)
{
    theAsker() = std::move(asker);
}

const DiskKey::Asker &DiskKey::asker()
{
    return theAsker();
}

void DiskKey::keep(const QUuid &vm, const QString &password)
{
    kept() = {vm, encoded(password)};
}

void DiskKey::forget()
{
    kept().key.reset();
}

void DiskKey::forgetOthers(const QUuid &vm)
{
    if (kept().vm != vm) {
        forget();
    }
}

bool DiskKey::isKept()
{
    return keys().isEmpty() && kept().key.has_value();
}

Error DiskKey::wrong()
{
    return Error{ErrorCode::Password, i18n("The password of the encrypted disks is not right."), {}};
}

DiskKey::Scope::Scope(const QString &password)
{
    if (!password.isEmpty()) {
        keys().append(encoded(password));
        m_added = true;
    }
}

DiskKey::Scope::~Scope()
{
    if (m_added) {
        keys().last().fill('\0');
        keys().removeLast();
    }
}

} // namespace PlasmaVm
