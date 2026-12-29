// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// plasma-vm: the command line tool.

#include "common.h"
#include "manpage.h"
#include "password.h"

#include "pvm_version.h"

#include <KAboutData>
#include <KLocalizedString>

#include <QCommandLineParser>
#include <QCoreApplication>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::Cli;

namespace
{

int usageError(const QString &message, const QString &help)
{
    err() << u"plasma-vm: "_s << message << u"\n\n"_s << help;
    err().flush();
    return Exit::Usage;
}

/// Finds the command whose words are the longest prefix of the arguments.
const CommandSpec *findCommand(const QStringList &arguments)
{
    const CommandSpec *best = nullptr;
    for (const CommandSpec &command : allCommands()) {
        if (command.words.size() <= arguments.size() && arguments.first(command.words.size()) == command.words
            && (best == nullptr || command.words.size() > best->words.size())) {
            best = &command;
        }
    }
    return best;
}

bool isGroup(const QString &word)
{
    for (const CommandSpec &command : allCommands()) {
        if (!command.hidden && command.words.size() > 1 && command.words.constFirst() == word) {
            return true;
        }
    }
    return false;
}

int dispatch(const QStringList &arguments)
{
    if (arguments.isEmpty()) {
        return usageError(i18n("No command given."), overviewHelp());
    }
    const QString &first = arguments.constFirst();
    if (first == u"help"_s || first == u"--help"_s || first == u"-h"_s) {
        out() << overviewHelp();
        out().flush();
        return Exit::Success;
    }
    if (first == u"--version"_s) {
        return dispatch({u"version"_s});
    }

    const CommandSpec *command = findCommand(arguments);
    if (command == nullptr) {
        if (isGroup(first)) {
            const bool help = arguments.contains(u"--help"_s) || arguments.contains(u"-h"_s);
            if (help) {
                out() << groupHelp(first);
                out().flush();
                return Exit::Success;
            }
            return usageError(i18n("\"%1\" needs a command.", first), groupHelp(first));
        }
        return usageError(i18n("\"%1\" is not a command.", first), overviewHelp());
    }

    QCommandLineParser parser;
    parser.setSingleDashWordOptionMode(QCommandLineParser::ParseAsCompactedShortOptions);
    const QCommandLineOption helpOption(QStringList{u"h"_s, u"help"_s});
    parser.addOption(helpOption);
    for (const OptionSpec &option : command->options) {
        parser.addOption(QCommandLineOption(option.name, option.description, option.valueName));
    }
    // For every command, because each may turn out to need the password of an encrypted disk.
    const QCommandLineOption passwordOption(u"password-stdin"_s);
    parser.addOption(passwordOption);
    const QStringList rest = arguments.mid(command->words.size());
    const bool parsedOk = parser.parse(QStringList{u"plasma-vm"_s} + rest);
    if (parser.isSet(helpOption)) {
        out() << commandHelp(*command);
        out().flush();
        return Exit::Success;
    }
    if (!parsedOk) {
        return usageError(parser.errorText(), commandHelp(*command));
    }

    Password::install();
    if (parser.isSet(passwordOption)) {
        Password::readFromInput();
    }
    Parsed parsed;
    parsed.positional = parser.positionalArguments();
    if (parsed.positional.size() < command->minPositional || parsed.positional.size() > command->maxPositional) {
        return usageError(i18n("Wrong number of arguments."), commandHelp(*command));
    }
    for (const OptionSpec &option : command->options) {
        if (parser.isSet(option.name)) {
            // Asking for the values of a plain switch makes Qt print a warning.
            parsed.set(option.name, option.valueName.isEmpty() ? QStringList() : parser.values(option.name));
        }
    }
    if (parsed.json()) {
        // Programs read this, so it is the same in every language (LNG-2).
        KLocalizedString::setLanguages({u"en_US"_s});
    }
    return command->run(parsed);
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    KLocalizedString::setApplicationDomain(QByteArrayLiteral("plasma-virtual-machines"));

    KAboutData about(u"plasma-vm"_s,
                     u"plasma-vm"_s,
                     QStringLiteral(PVM_VERSION_STRING),
                     i18n("Manage virtual machines that run directly on QEMU"),
                     KAboutLicense::GPL_V2,
                     i18n("Copyright 2026 The plasma-virtual-machines authors"));
    about.setLicense(KAboutLicense::GPL_V2, KAboutLicense::OrLaterVersions);
    KAboutData::setApplicationData(about);

    return dispatch(QCoreApplication::arguments().mid(1));
}
