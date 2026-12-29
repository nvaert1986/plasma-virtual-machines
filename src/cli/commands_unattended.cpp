// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "commands_unattended.h"

#include "config/vmstore.h"
#include "manage/vmmanager.h"
#include "password.h"
#include "profile/appliances.h"
#include "unattended/firststart.h"
#include "unattended/passwordhash.h"
#include "unattended/unattendedinstall.h"
#include "unattended/windowsmedia.h"
#include "util/fileio.h"

#include <KLocalizedString>

#include <QJsonObject>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Cli
{

namespace
{

constexpr qint64 MaxScriptBytes = 1024LL * 1024;

Result<WindowsEdition> findEdition(const QString &iso, const QString &name)
{
    const Result<QList<WindowsEdition>> editions = WindowsMedia::readIso(iso);
    if (!editions) {
        return fail(editions.error());
    }
    QStringList names;
    for (const WindowsEdition &edition : *editions) {
        if (edition.name.compare(name, Qt::CaseInsensitive) == 0 || edition.displayName.compare(name, Qt::CaseInsensitive) == 0) {
            return edition;
        }
        names.append(edition.name);
    }
    return fail(ErrorCode::NotFound, i18n("The ISO file has no edition \"%1\".", name), {i18n("It has: %1", names.join(u", "_s))});
}

int runStatus(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const std::optional<UnattendedState> state = UnattendedState::load(target->vm.folder);
    const QString word = !state ? u"none"_s : state->isReady ? u"ready"_s : u"installing"_s;
    if (parsed.json()) {
        QJsonObject object{{u"state"_s, word}};
        if (state) {
            object.insert(u"system"_s, state->system);
            object.insert(u"reportsReady"_s, state->reportsReady);
        }
        printJson(object);
        return Exit::Success;
    }
    out() << (!state               ? i18n("No system is installing itself in this virtual machine.")
                  : state->isReady ? i18n("%1 is installed.", state->system)
                                   : i18n("%1 is installing itself.", state->system))
          << u"\n"_s;
    if (state && !state->isReady && !state->reportsReady) {
        out() << i18n("It cannot tell when it is ready. When you see that it is, run: %1", u"plasma-vm unattended ready"_s) << u"\n"_s;
    }
    out().flush();
    return Exit::Success;
}

int runReady(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const Status finished = UnattendedInstall::finish(target->vm);
    return finished ? Exit::Success : reportError(finished.error());
}

/// The files with keys and own configuration are read here, so that a mistake is seen before anything changes.
Result<FirstStartData> readFirstStart(const Parsed &parsed)
{
    if (parsed.isSet(u"licence"_s)) {
        return fail(ErrorCode::Usage, i18n("--licence is only for a FortiGate-VM."));
    }
    FirstStartData data;
    data.hostName = parsed.value(u"name"_s);
    data.userName = parsed.value(u"user"_s);
    data.address = parsed.value(u"address"_s);
    data.gateway = parsed.value(u"gateway"_s);
    data.dnsServers = parsed.values(u"dns"_s);
    const QStringList keyFiles = parsed.values(u"ssh-key"_s);
    for (const QString &file : keyFiles) {
        const Result<QByteArray> text = readFileLimited(file, CloudInit::MaxOwnBytes);
        const Result<QStringList> keys = text ? CloudInit::keysFrom(*text) : fail(text.error());
        if (!keys) {
            return fail(keys.error().code, file + u": "_s + keys.error().message);
        }
        data.sshKeys += *keys;
    }
    if (parsed.isSet(u"config"_s)) {
        Result<QByteArray> text = readFileLimited(parsed.value(u"config"_s), CloudInit::MaxOwnBytes);
        if (!text) {
            return fail(text.error());
        }
        data.ownConfig = std::move(*text);
    }
    const bool asks = !data.userName.isEmpty() && (data.sshKeys.isEmpty() || parsed.isSet(u"password"_s));
    // Everything but the password, so that nobody types that for nothing.
    FirstStartData trial = data;
    if (asks) {
        trial.passwordHash = u"$6$abcdefgh$"_s + QString(86, u'a');
    }
    if (const Status valid = trial.check(); !valid) {
        return fail(valid.error());
    }
    if (asks) {
        const Result<QString> password = Password::askForAccount(data.userName);
        const Result<QString> hash = password ? PasswordHash::make(*password) : fail(password.error());
        if (!hash) {
            return fail(hash.error());
        }
        data.passwordHash = *hash;
    }
    return data;
}

/// APL-2.
Result<QByteArray> readFortiGate(const Parsed &parsed)
{
    for (const QString &option : {u"name"_s, u"user"_s, u"ssh-key"_s, u"password"_s, u"address"_s, u"gateway"_s, u"dns"_s}) {
        if (parsed.isSet(option)) {
            return fail(ErrorCode::Usage,
                        i18n("A FortiGate-VM reads a configuration and a licence, with --config and --licence. It does not know --%1.", option));
        }
    }
    FortiGateStart start;
    for (const auto &[option, target] : {std::pair{u"config"_s, &start.config}, {u"licence"_s, &start.licence}}) {
        if (parsed.isSet(option)) {
            Result<QByteArray> content = readFileLimited(parsed.value(option), 16LL * 1024 * 1024);
            if (!content) {
                return fail(content.error());
            }
            *target = std::move(*content);
        }
    }
    return start.disc();
}

int runFirstStart(const Parsed &parsed)
{
    const Result<Target> target = loadTarget(parsed.positional.at(0));
    if (!target) {
        return reportError(target.error());
    }
    const QString name = target->vm.validConfig().name;
    if (parsed.isSet(u"cancel"_s)) {
        const Status taken = FirstStart::takeOut(target->vm);
        return taken ? Exit::Success : reportError(taken.error());
    }
    if (parsed.isSet(u"status"_s)) {
        const bool pending = FirstStart::isPending(target->vm.folder);
        out() << (pending ? i18n("The disc for the first start is in %1.", name) : i18n("There is no disc for a first start in %1.", name)) << u"\n"_s;
        out().flush();
        return Exit::Success;
    }
    if (VmManager::isRunningFromFolder(target->vm)) {
        return reportError(Error{ErrorCode::WrongState, i18n("%1 is running. Stop it first.", name), {}});
    }
    VmConfig config = target->vm.validConfig();
    const Appliance *appliance = Appliances::find(config.os);
    const bool isFortiGate = appliance != nullptr && appliance->firstConfig == Appliance::FirstConfig::FortiGate;
    const Result<QByteArray> disc = isFortiGate ? readFortiGate(parsed) : readFirstStart(parsed).and_then([&config](const FirstStartData &data) {
        return FirstStart::discFor(config, data);
    });
    if (!disc) {
        return reportError(disc.error());
    }
    if (const Status prepared = FirstStart::prepareDisc(target->vm.folder, config, *disc); !prepared) {
        return reportError(prepared.error());
    }
    if (const Status saved = VmStore::save(target->vm.folder, config); !saved) {
        return reportError(saved.error());
    }
    out() << (isFortiGate ? i18n("%1 reads this at its first start, and after a factory reset. The disc is taken out by itself after that.", name)
                          : i18n("%1 sets itself up at its next start, when it has cloud-init. The disc is taken out by itself after that.", name))
          << u"\n"_s;
    out().flush();
    return Exit::Success;
}

int runFirstStartWatch(const Parsed &parsed)
{
    return FirstStart::watch(QUuid::fromString(parsed.positional.at(0)));
}

int runWatch(const Parsed &parsed)
{
    return UnattendedInstall::watch(QUuid::fromString(parsed.positional.at(0)));
}

} // namespace

QList<OptionSpec> unattendedOptions()
{
    return {
        OptionSpec{u"unattended"_s,
                   u"edition"_s,
                   i18n("Let the system install itself from the ISO file, without questions. For Microsoft Windows give the edition, as in: plasma-vm os "
                        "editions <iso>. "
                        "For Debian and Fedora give the desktop: plasma, gnome or none. The password of the account is asked.")},
        OptionSpec{u"user"_s, u"name"_s, i18n("With --unattended: the name of the account.")},
        OptionSpec{u"computer-name"_s, u"name"_s, i18n("With --unattended: the name of the computer (default: made from the name of the virtual machine).")},
        OptionSpec{u"keyboard"_s, u"layout"_s, i18n("With --unattended: the keyboard, such as us(intl) or de (default: that of this computer).")},
        OptionSpec{u"region"_s,
                   u"name"_s,
                   i18n("With --unattended: how dates and numbers look, and for Linux also the language, such as en-GB (default: that of this computer).")},
        OptionSpec{u"time-zone"_s, u"name"_s, i18n("With --unattended: such as Europe/London (default: that of this computer).")},
        OptionSpec{u"product-key"_s, u"key"_s, i18n("With --unattended: the product key. Without one Microsoft Windows is not activated.")},
        OptionSpec{u"script"_s, u"file"_s, i18n("With --unattended: a PowerShell script that runs once at the end of the installation.")},
    };
}

namespace
{

Result<LinuxAnswers> readLinuxAnswers(const Parsed &parsed, const LinuxMedium &medium, const QString &vmName)
{
    LinuxAnswers answers = LinuxInstall::proposal(medium, vmName);
    const QString desktop = parsed.value(u"unattended"_s);
    if (desktop == "plasma"_L1) {
        answers.desktop = LinuxAnswers::Desktop::Plasma;
    } else if (desktop == "gnome"_L1) {
        answers.desktop = LinuxAnswers::Desktop::Gnome;
    } else if (desktop != "none"_L1) {
        return fail(ErrorCode::Usage, i18n("With an ISO file of %1, --unattended takes the desktop: plasma, gnome or none.", medium.name));
    }
    for (const QString &option : {u"product-key"_s, u"script"_s}) {
        if (parsed.isSet(option)) {
            return fail(ErrorCode::Usage, i18n("--%1 is only for Microsoft Windows.", option));
        }
    }
    answers.userName = parsed.value(u"user"_s);
    if (answers.userName.isEmpty()) {
        return fail(ErrorCode::Usage, i18n("--unattended needs the name of the account, with --user."));
    }
    if (parsed.isSet(u"computer-name"_s)) {
        answers.hostName = parsed.value(u"computer-name"_s);
    }
    if (parsed.isSet(u"keyboard"_s)) {
        answers.keyboard = parsed.value(u"keyboard"_s);
    }
    if (parsed.isSet(u"region"_s)) {
        answers.language = parsed.value(u"region"_s).replace(u'-', u'_');
    }
    if (parsed.isSet(u"time-zone"_s)) {
        answers.timeZone = parsed.value(u"time-zone"_s);
    }
    // Everything but the password, so that nobody types that for nothing.
    LinuxAnswers trial = answers;
    trial.passwordHash = u"$6$abcdefgh$"_s + QString(86, u'a');
    if (const Status valid = trial.check(); !valid) {
        return fail(valid.error());
    }
    const Result<QString> password = Password::askForAccount(answers.userName);
    const Result<QString> hash = password ? PasswordHash::make(*password) : fail(password.error());
    if (!hash) {
        return fail(hash.error());
    }
    answers.passwordHash = *hash;
    return answers;
}

} // namespace

Result<UnattendedAnswers> readAnswers(const Parsed &parsed, const QString &vmName, const QString &iso)
{
    if (!parsed.isSet(u"unattended"_s)) {
        const QList<OptionSpec> options = unattendedOptions();
        for (const OptionSpec &option : options) {
            if (parsed.isSet(option.name)) {
                return fail(ErrorCode::Usage, i18n("--%1 only works together with --unattended.", option.name));
            }
        }
        return UnattendedAnswers{};
    }
    if (iso.isEmpty()) {
        return fail(ErrorCode::Usage, i18n("--unattended needs the ISO file of the system, with --iso."));
    }
    if (const Result<LinuxMedium> medium = LinuxMedia::readIso(iso)) {
        Result<LinuxAnswers> answers = readLinuxAnswers(parsed, *medium, vmName);
        return answers ? Result<UnattendedAnswers>(UnattendedAnswers{.linux = std::move(*answers)}) : fail(answers.error());
    }
    const Result<WindowsEdition> edition = findEdition(iso, parsed.value(u"unattended"_s));
    if (!edition) {
        return fail(edition.error());
    }
    WindowsAnswers answers = AnswerFile::proposal(*edition, vmName);
    answers.userName = parsed.value(u"user"_s);
    if (answers.userName.isEmpty()) {
        return fail(ErrorCode::Usage, i18n("--unattended needs the name of the account, with --user."));
    }
    if (parsed.isSet(u"computer-name"_s)) {
        answers.computerName = parsed.value(u"computer-name"_s);
    }
    if (parsed.isSet(u"keyboard"_s)) {
        const QList<WindowsRegional::Choice> &keyboards = WindowsRegional::keyboards();
        const auto keyboard = std::ranges::find(keyboards, parsed.value(u"keyboard"_s), &WindowsRegional::Choice::layout);
        if (keyboard == keyboards.cend()) {
            QStringList layouts;
            std::ranges::transform(keyboards, std::back_inserter(layouts), &WindowsRegional::Choice::layout);
            layouts.sort();
            return fail(ErrorCode::Usage,
                        i18n("Microsoft Windows does not have the keyboard \"%1\".", parsed.value(u"keyboard"_s)),
                        {i18n("Possible: %1", layouts.join(u", "_s))});
        }
        answers.keyboard = keyboard->id;
    }
    if (parsed.isSet(u"region"_s)) {
        answers.region = parsed.value(u"region"_s);
    }
    if (parsed.isSet(u"time-zone"_s)) {
        const QString zone = parsed.value(u"time-zone"_s);
        // Both the name that Linux has for it and the one of Windows.
        answers.timeZone = zone.contains(u'/') ? WindowsRegional::timeZoneFor(zone.toLatin1()) : zone;
        if (zone.contains(u'/') && answers.timeZone == "UTC"_L1) {
            return fail(ErrorCode::Usage, i18n("There is no time zone \"%1\".", zone));
        }
    }
    answers.productKey = parsed.value(u"product-key"_s);
    if (parsed.isSet(u"script"_s)) {
        Result<QByteArray> script = readFileLimited(parsed.value(u"script"_s), MaxScriptBytes);
        if (!script) {
            return fail(script.error());
        }
        answers.ownScript = std::move(*script);
    }
    // Everything but the password, so that nobody types that for nothing.
    WindowsAnswers trial = answers;
    trial.password = u"aA1!bB2?cC3"_s;
    if (const Status valid = trial.check(); !valid) {
        return fail(valid.error());
    }
    const Result<QString> password = Password::askForAccount(answers.userName);
    if (!password) {
        return fail(password.error());
    }
    answers.password = *password;
    return UnattendedAnswers{.windows = std::move(answers)};
}

QList<CommandSpec> unattendedCommands()
{
    return {
        CommandSpec{{u"unattended"_s, u"status"_s}, u"<vm>"_s, 1, 1, i18n("Tell whether a system is still installing itself."), {jsonOption()}, runStatus},
        CommandSpec{{u"unattended"_s, u"ready"_s},
                    u"<vm>"_s,
                    1,
                    1,
                    i18n("Say that the installation is ready, when the virtual machine cannot tell that itself. Takes the CDs out and removes the answers."),
                    {},
                    runReady},
        CommandSpec{
            {u"first-start"_s},
            u"<vm>"_s,
            1,
            1,
            i18n("Set up a guest that has cloud-init at its next start, such as the cloud image of a distribution. The password of the account is asked, "
                 "and only its hash is written down."),
            {OptionSpec{u"name"_s, u"name"_s, i18n("The name of the computer.")},
             OptionSpec{u"user"_s, u"name"_s, i18n("The name of an account that can manage the system.")},
             OptionSpec{u"ssh-key"_s, u"file"_s, i18n("A file with public keys for that account. Can be given more than once.")},
             OptionSpec{u"password"_s, {}, i18n("Also ask a password when there is a key.")},
             OptionSpec{u"address"_s, u"address"_s, i18n("The address of the first network card, such as 192.0.2.5/24 (default: the network gives one).")},
             OptionSpec{u"gateway"_s, u"address"_s, i18n("With --address: the gateway.")},
             OptionSpec{u"dns"_s, u"address"_s, i18n("With --address: a name server. Can be given more than once.")},
             OptionSpec{u"config"_s,
                        u"file"_s,
                        i18n("Own configuration for cloud-init, which begins with \"#cloud-config\" or is a script. For a FortiGate-VM: commands of FortiOS.")},
             OptionSpec{u"licence"_s, u"file"_s, i18n("For a FortiGate-VM: the file with its licence.")},
             OptionSpec{u"status"_s, {}, i18n("Only tell whether the disc is still there.")},
             OptionSpec{u"cancel"_s, {}, i18n("Take the disc out and remove it.")}},
            runFirstStart},
        CommandSpec{{u"internal"_s, u"first-start-watch"_s}, u"<uuid>"_s, 1, 1, {}, {}, runFirstStartWatch, true},
        CommandSpec{{u"internal"_s, u"install-watch"_s}, u"<uuid>"_s, 1, 1, {}, {}, runWatch, true},
    };
}

} // namespace PlasmaVm::Cli
