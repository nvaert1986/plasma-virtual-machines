// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "password.h"

#include "common.h"

#include "storage/diskkey.h"
#include "storage/wallet.h"

#include <KLocalizedString>

#include <QScopeGuard>

#include <array>
#include <cstdio>
#include <termios.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Cli::Password
{

namespace
{

struct Ways {
    bool input = false;
    bool remember = false;
    bool silent = false;
};
Ways &ways()
{
    static Ways used;
    return used;
}

/// One line, byte by byte, so that the next one stays for whoever reads after this.
std::optional<QString> readLine()
{
    constexpr qsizetype MaxBytes = 4096;
    QByteArray line;
    char byte = 0;
    while (line.size() < MaxBytes) {
        const ssize_t count = ::read(STDIN_FILENO, &byte, 1);
        if (count <= 0) {
            break;
        }
        if (byte == '\n') {
            return QString::fromUtf8(line);
        }
        line.append(byte);
    }
    return line.isEmpty() ? std::nullopt : std::optional(QString::fromUtf8(line));
}

/// @p notPossible is what to say when there is no terminal.
Result<QString> ask(const QString &question, const QString &notPossible)
{
    const Error none{ErrorCode::Password, i18n("No password was given."), {}};
    if (ways().input) {
        const std::optional<QString> line = readLine();
        return line && !line->isEmpty() ? Result<QString>(*line) : fail(none);
    }
    if (::isatty(STDIN_FILENO) == 0) {
        return fail(ErrorCode::Password, notPossible);
    }
    // Not on the standard output, which may go to a file.
    err() << question << u" "_s;
    err().flush();
    termios before{};
    ::tcgetattr(STDIN_FILENO, &before);
    termios quiet = before;
    quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO);
    ::tcsetattr(STDIN_FILENO, TCSAFLUSH, &quiet);
    const auto loud = qScopeGuard([&before] {
        ::tcsetattr(STDIN_FILENO, TCSAFLUSH, &before);
        err() << u"\n"_s;
        err().flush();
    });
    const std::optional<QString> line = readLine();
    return line && !line->isEmpty() ? Result<QString>(*line) : fail(none);
}

Result<QString> ask(const QString &question)
{
    return ask(question, i18n("The disks are encrypted. Run this on a terminal to type their password, or add --password-stdin."));
}

Result<DiskKey::Answer> answer(const DiskKey::Question &question)
{
    // A few times, as at a login.
    constexpr int MaxTries = 3;
    static int tries = 0;
    tries = question.again ? tries + 1 : 1;
    // What was given on purpose goes before what was remembered once.
    if (!question.again && !ways().input) {
        if (const std::optional<QString> remembered = Wallet::read(question.vm)) {
            return DiskKey::Answer{*remembered, {}};
        }
    }
    if (ways().silent) {
        return fail(ErrorCode::Password,
                    question.again
                        ? i18n("The password of the encrypted disks of %1 in KWallet is not right any more, so it cannot start by itself.", question.name)
                        : i18n("The disks of %1 are encrypted and their password is not remembered in KWallet, so it cannot start by itself.", question.name));
    }
    if (question.again && (ways().input || tries > MaxTries)) {
        return fail(DiskKey::wrong());
    }
    if (question.again) {
        err() << i18n("That is not the password.") << u"\n"_s;
    }
    const Result<QString> password =
        ask(question.name.isEmpty() ? i18n("Password of the encrypted disks:") : i18n("Password of the encrypted disks of %1:", question.name));
    if (!password) {
        return fail(password.error());
    }
    std::function<void()> accepted;
    if (ways().remember) {
        accepted = [vm = question.vm, password = *password] {
            if (const Status kept = Wallet::write(vm, password); !kept) {
                err() << i18n("Warning: %1", kept.error().message) << u"\n"_s;
                err().flush();
            }
        };
    }
    return DiskKey::Answer{*password, accepted};
}

} // namespace

void readFromInput()
{
    ways().input = true;
}

void rememberNext()
{
    ways().remember = true;
}

void neverAsk()
{
    ways().silent = true;
}

void install()
{
    DiskKey::setAsker(&answer);
}

Result<QString> askNew()
{
    if (!ways().input && ::isatty(STDIN_FILENO) != 0) {
        err() << i18n("Nobody can read an encrypted disk without its password, and there is no way to find it again. Keep it in a safe place.") << u"\n"_s;
    }
    const Result<QString> password = ask(i18n("New password:"));
    if (!password) {
        return password;
    }
    if (const Status usable = DiskKey::checkNew(*password); !usable) {
        return fail(usable.error());
    }
    if (!ways().input) {
        const Result<QString> again = ask(i18n("Again:"));
        if (!again) {
            return again;
        }
        if (*again != *password) {
            return fail(ErrorCode::Usage, i18n("The two passwords are not the same."));
        }
    }
    return password;
}

Result<QString> askForKey(const QString &question)
{
    return ask(question, i18n("The partition is encrypted. Run this on a terminal to type its key, or add --key-file or --password-stdin."));
}

Result<QString> askForAccount(const QString &name)
{
    const QString notPossible = i18n("Run this on a terminal to type the password of the account, or add --password-stdin.");
    Result<QString> password = ask(i18n("New password for the account %1:", name), notPossible);
    if (password && !ways().input) {
        const Result<QString> again = ask(i18n("Again:"), notPossible);
        if (!again) {
            return again;
        }
        if (*again != *password) {
            return fail(ErrorCode::Usage, i18n("The two passwords are not the same."));
        }
    }
    return password;
}

} // namespace PlasmaVm::Cli::Password
