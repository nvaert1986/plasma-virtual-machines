// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "util/result.h"

#include <QByteArray>
#include <QString>
#include <QUuid>

#include <functional>
#include <optional>

namespace PlasmaVm
{

/// The password of the encrypted disks of the VM that this thread works on (STO-12). All encrypted
/// disks of one VM have the same.
///
/// It is not a parameter of everything between the question to the user and the image, but only holds
/// for as long as a Scope exists, and only in the thread of that.
class DiskKey
{
public:
    static constexpr int MinCharacters = 8;
    static constexpr int MaxCharacters = 512;

    /// Whether a new disk may get @p password.
    [[nodiscard]] static Status checkNew(const QString &password);

    /// What this thread may use now.
    [[nodiscard]] static std::optional<QByteArray> current();
    /// current(), or an error with ErrorCode::Password.
    [[nodiscard]] static Result<QByteArray> needed();
    [[nodiscard]] static Error wrong();

    /// Who asks the user, when an operation finds out that it needs the password.
    struct Question {
        QUuid vm;
        QString name;
        /// The answer before this one was not right.
        bool again = false;
    };
    struct Answer {
        QString password;
        /// Called when the password opened the disks. May be empty.
        std::function<void()> accepted;
    };
    using Asker = std::function<Result<Answer>(const Question &)>;
    /// For the whole program, before any thread starts. @p asker is called in the thread of the operation.
    static void setAsker(Asker asker);
    [[nodiscard]] static const Asker &asker();
    /// Keeps an answer for as long as this thread exists, or until it works on another VM.
    static void keep(const QUuid &vm, const QString &password);
    static void forget();
    static void forgetOthers(const QUuid &vm);
    /// Whether the present password comes from keep().
    [[nodiscard]] static bool isKept();

    class Scope
    {
    public:
        /// An empty password changes nothing.
        explicit Scope(const QString &password);
        ~Scope();
        Scope(const Scope &) = delete;
        Scope &operator=(const Scope &) = delete;

    private:
        bool m_added = false;
    };
};

} // namespace PlasmaVm
