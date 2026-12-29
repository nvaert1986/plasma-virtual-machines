// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QByteArray>
#include <QString>

#include <memory>

namespace PlasmaVm
{

/// A secret for another program, which reads it once through a pipe. So it is on no command line, in
/// no variable and in no file.
class SecretFile
{
public:
    /// The largest secret, which always fits in a pipe.
    static constexpr qsizetype MaxBytes = 4096;

    [[nodiscard]] static Result<std::shared_ptr<SecretFile>> create(const QByteArray &secret);
    ~SecretFile();
    SecretFile(const SecretFile &) = delete;
    SecretFile &operator=(const SecretFile &) = delete;

    /// The end to read from. It closes by itself when another program is executed.
    [[nodiscard]] int descriptor() const;
    /// The name for a program that inherited the descriptor.
    [[nodiscard]] QString path() const;

private:
    explicit SecretFile(int descriptor);

    int m_descriptor;
};

} // namespace PlasmaVm
