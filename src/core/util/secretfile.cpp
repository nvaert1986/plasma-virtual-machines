// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "util/secretfile.h"

#include <KLocalizedString>

#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

SecretFile::SecretFile(int descriptor)
    : m_descriptor(descriptor)
{
}

SecretFile::~SecretFile()
{
    ::close(m_descriptor);
}

Result<std::shared_ptr<SecretFile>> SecretFile::create(const QByteArray &secret)
{
    if (secret.size() > MaxBytes) {
        return fail(ErrorCode::Usage, i18n("The password is too long."));
    }
    std::array<int, 2> ends{-1, -1};
    if (::pipe2(ends.data(), O_CLOEXEC) != 0) {
        return fail(ErrorCode::Io, i18n("Cannot pass on the password: %1", QString::fromLocal8Bit(std::strerror(errno))));
    }
    std::shared_ptr<SecretFile> file(new SecretFile(ends[0]));
    const bool written = ::write(ends[1], secret.constData(), static_cast<std::size_t>(secret.size())) == secret.size();
    // The reader gets the end of the file after the secret.
    ::close(ends[1]);
    if (!written) {
        return fail(ErrorCode::Io, i18n("Cannot pass on the password: %1", QString::fromLocal8Bit(std::strerror(errno))));
    }
    return file;
}

int SecretFile::descriptor() const
{
    return m_descriptor;
}

QString SecretFile::path() const
{
    return u"/proc/self/fd/%1"_s.arg(m_descriptor);
}

} // namespace PlasmaVm
