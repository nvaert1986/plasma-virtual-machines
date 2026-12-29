// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "manage/inventory.h"
#include "manage/vmmanager.h"
#include "util/result.h"
#include "util/taskcontrol.h"

#include <KLocalizedString>

#include <csignal>

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <QTextStream>

namespace PlasmaVm::Cli
{

/// Process exit codes (CLI-3).
namespace Exit
{
inline constexpr int Success = 0;
inline constexpr int Failure = 1;
inline constexpr int Usage = 2;
inline constexpr int NotFound = 3;
inline constexpr int WrongState = 4;
inline constexpr int Preflight = 5;
inline constexpr int InvalidConfig = 6;
inline constexpr int Timeout = 7;
} // namespace Exit

/// One option of a command. An empty value name makes it a flag.
struct OptionSpec {
    QString name;
    QString valueName;
    QString description;
};

/// The parsed arguments of one command invocation.
class Parsed
{
public:
    QStringList positional;

    [[nodiscard]] bool isSet(const QString &name) const;
    [[nodiscard]] QString value(const QString &name) const;
    [[nodiscard]] QStringList values(const QString &name) const;

    /// `--json` was given.
    [[nodiscard]] bool json() const;

    void set(const QString &name, const QStringList &values);

private:
    QHash<QString, QStringList> m_options;
};

/// One command of the tool. The table of these drives parsing, `--help` and the man page.
struct CommandSpec {
    /// The words that select the command, such as {"disk", "add"}.
    QStringList words;
    /// Placeholder text for the positional arguments, such as "<vm> <new-name>".
    QString positionalHelp;
    int minPositional = 0;
    int maxPositional = 0;
    QString summary;
    QList<OptionSpec> options;
    int (*run)(const Parsed &) = nullptr;
    /// Hidden commands are used by the application itself and left out of the help.
    bool hidden = false;
};

/// All commands, defined across the commands_*.cpp files.
[[nodiscard]] QList<CommandSpec> vmCommands();
[[nodiscard]] QList<CommandSpec> deviceCommands();
[[nodiscard]] QList<CommandSpec> computerCommands();
[[nodiscard]] QList<CommandSpec> cardCommands();
[[nodiscard]] QList<CommandSpec> lifecycleCommands();
[[nodiscard]] QList<CommandSpec> miscCommands();
[[nodiscard]] QList<CommandSpec> snapshotCommands();
[[nodiscard]] QList<CommandSpec> imageCommands();
[[nodiscard]] QList<CommandSpec> templateCommands();
[[nodiscard]] QList<CommandSpec> unattendedCommands();
[[nodiscard]] QList<CommandSpec> fileCommands();
[[nodiscard]] const QList<CommandSpec> &allCommands();

/// Common options.
[[nodiscard]] OptionSpec jsonOption();
[[nodiscard]] OptionSpec yesOption();

/// Standard output and standard error as text streams.
[[nodiscard]] QTextStream &out();
[[nodiscard]] QTextStream &err();

/// Prints an error to standard error and returns the exit code for it.
int reportError(const Error &error);
[[nodiscard]] int exitCodeFor(ErrorCode code);

/// Prints a JSON document to standard output (CLI-2).
void printJson(const QJsonObject &object);

/// Prints rows as a table with aligned columns; the first row is the header.
void printTable(const QList<QStringList> &rows);

/// Reads one of @p choices by the name it has in the configuration.
template<typename E>
[[nodiscard]] Result<E> parseChoice(const QString &text, const QList<E> &choices)
{
    QStringList names;
    for (const E choice : choices) {
        if (toString(choice) == text) {
            return choice;
        }
        names.append(toString(choice));
    }
    return fail(ErrorCode::Usage, i18n("\"%1\" is not possible here. Choose one of: %2", text, names.join(QStringLiteral(", "))));
}

/// The connection of a network card from the options --bridge, --network and --host-interface and
/// the option @p typeOption, which may be left out when one of the first two is there (CLI-12).
[[nodiscard]] Result<VmManager::NicLink> parseNicLink(const Parsed &parsed, const QString &typeOption);

/// Asks for confirmation of a destructive action (CLI-4). Returns Success when the
/// action may proceed, otherwise the exit code to end with.
[[nodiscard]] int confirm(const Parsed &parsed, const QString &question);

/// Asks whether the VM may have what its settings name of this computer, unless the user agreed before
/// (CFG-36). Returns Success or the exit code to end with.
[[nodiscard]] int agreeToThings(const Parsed &parsed, const KnownVm &vm);

/// Prints the progress of a long operation on one line, when a person is looking.
[[nodiscard]] TaskControl terminalProgress(const QString &what);

using World = Inventory;

[[nodiscard]] Result<World> loadWorld();

/// Loads the world and one readable VM, the start of nearly every command that changes one.
struct Target {
    World world;
    KnownVm vm;
    VmConfig config;
};
[[nodiscard]] Result<Target> loadTarget(const QString &reference);

/// Saves the changed configuration, says @p message, and applies it to the VM when that runs.
int saveAndReport(const Target &target, VmConfig &config, const QString &message);

/// Finds a VM by name, UUID, unique UUID prefix of at least 8 characters, or folder
/// path (CLI-1).
[[nodiscard]] Result<KnownVm> findVm(const World &world, const QString &reference);

/// As findVm(), but the VM must have a readable configuration.
[[nodiscard]] Result<KnownVm> findReadableVm(const World &world, const QString &reference);

using VmManager::isRunningFromFolder;

/// Ctrl+C, and the end of the session, wait while this exists. Stopping between two steps would leave
/// a guest paused, or a VM that is only half put back.
class SignalsHeld
{
public:
    SignalsHeld();
    ~SignalsHeld();
    SignalsHeld(const SignalsHeld &) = delete;
    SignalsHeld &operator=(const SignalsHeld &) = delete;

    /// Whether one of them waits.
    [[nodiscard]] static bool isPending();

private:
    sigset_t m_before{};
};

/// Memory in a short human form, such as `2 GiB`.
/// Applies the saved configuration to a VM that runs, as far as possible, and says what was done
/// and what waits (PLUG-1). Does nothing for one that is off.
void applyToRunning(const KnownVm &vm, const VmConfig &config);

[[nodiscard]] QString formatMemory(qint64 sizeMiB);

/// "on"/"off", "yes"/"no", "true"/"false", "1"/"0".
[[nodiscard]] Result<bool> parseBool(const QString &text);

} // namespace PlasmaVm::Cli
