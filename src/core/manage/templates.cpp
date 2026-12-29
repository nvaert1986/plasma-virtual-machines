// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "manage/templates.h"

#include "config/vmstore.h"
#include "manage/vmcopy.h"
#include "manage/vmmanager.h"
#include "osinfo/oslist.h"
#include "qemu/commandline.h"
#include "qmp/qemuguestagent.h"
#include "snapshot/snapshots.h"
#include "unattended/firststart.h"
#include "unattended/unattendedinstall.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDeadlineTimer>
#include <QJsonArray>
#include <QThread>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Templates
{

namespace
{

constexpr auto Sysprep = R"(C:\Windows\System32\Sysprep\sysprep.exe)"_L1;
constexpr auto SysprepLog = R"(C:\Windows\System32\Sysprep\Panther\setupact.log)"_L1;

std::unexpected<Error> sysprepFailed(const QString &detail)
{
    return fail(ErrorCode::Failure,
                i18n("sysprep did not finish, so this stays a virtual machine. What went wrong is in this file of the guest: %1", QString(SysprepLog)),
                {detail});
}

/// Windows 11 encrypts its disk by itself, and sysprep refuses a disk that is encrypted. As long as there is no key,
/// everybody can read that disk, so turning it off takes nothing away. Keys mean that somebody wanted it.
/// A Windows without BitLocker says nothing, and sysprep judges for itself.
constexpr auto DecryptScript =
    "$v = Get-BitLockerVolume $env:SystemDrive -ErrorAction SilentlyContinue; "
    "if (-not $v -or $v.VolumeStatus -eq 'FullyDecrypted') { 'ready' } "
    "elseif ($v.ProtectionStatus -ne 'Off' -or $v.KeyProtector.Count -gt 0) { 'protected' } "
    "else { if ($v.VolumeStatus -ne 'DecryptionInProgress') { $v | Disable-BitLocker | Out-Null }; 'decrypting' }"_L1;

/// What the script says, or nothing when the guest does not tell in time.
std::optional<QString> outputOf(const AgentCall &ask, QLatin1StringView script, const std::function<bool()> &hasToStop, const SysprepTimes &times)
{
    const Result<QJsonValue> started = ask(u"guest-exec"_s,
                                           {{u"path"_s, u"powershell.exe"_s},
                                            {u"arg"_s, QJsonArray{u"-NoProfile"_s, u"-NonInteractive"_s, u"-Command"_s, QString(script)}},
                                            {u"capture-output"_s, true}});
    if (!started) {
        return std::nullopt;
    }
    const QJsonValue process = started->toObject().value("pid"_L1);
    const QDeadlineTimer patience(times.offMs);
    while (!hasToStop() && !patience.hasExpired()) {
        QThread::msleep(static_cast<unsigned long>(times.pollMs));
        const Result<QJsonValue> state = ask(u"guest-exec-status"_s, {{u"pid"_s, process}});
        if (state && state->toObject().value("exited"_L1).toBool()) {
            return QString::fromUtf8(QByteArray::fromBase64(state->toObject().value("out-data"_L1).toString().toLatin1())).trimmed();
        }
        if (!state && state.error().code == ErrorCode::Failure) {
            // The agent answers, but does not know it.
            return std::nullopt;
        }
    }
    return std::nullopt;
}

/// Success when nothing keeps sysprep from starting.
Status decrypt(const AgentCall &ask, const std::function<bool()> &isOff, const TaskControl &control, const SysprepTimes &times)
{
    const auto hasToStop = [&] {
        return control.isCancelled() || isOff();
    };
    const QDeadlineTimer limit(times.limitMs);
    while (true) {
        const std::optional<QString> state = outputOf(ask, DecryptScript, hasToStop, times);
        if (control.isCancelled()) {
            return fail(ErrorCode::Cancelled, i18n("It was not made a template."));
        }
        if (isOff()) {
            return fail(ErrorCode::WrongState, i18n("The guest was turned off before sysprep could start, so this stays a virtual machine."));
        }
        if (state == u"protected"_s) {
            return fail(ErrorCode::WrongState,
                        i18n("The disk of this Microsoft Windows is protected with BitLocker, and sysprep refuses that. Turn BitLocker off in the guest first, "
                             "and wait until the disk is decrypted."));
        }
        if (state != u"decrypting"_s) {
            return {};
        }
        if (limit.hasExpired()) {
            return fail(ErrorCode::Timeout, i18n("Microsoft Windows did not finish decrypting its disk, so this stays a virtual machine."));
        }
        QThread::msleep(static_cast<unsigned long>(times.pollMs));
    }
}

} // namespace

Status change(const KnownVm &vm, bool toTemplate)
{
    // Nobody may start it in between.
    const Result<FolderLock> lock = FolderLock::acquire(vm.folder, 10000);
    if (!lock) {
        return fail(lock.error());
    }
    Result<VmConfig> config = VmStore::load(vm.folder);
    if (!config) {
        return fail(config.error());
    }
    if (config->isTemplate == toTemplate) {
        return fail(ErrorCode::WrongState, toTemplate ? i18n("%1 is a template already.", config->name) : i18n("%1 is not a template.", config->name));
    }
    if (VmManager::isRunningFromFolder(KnownVm{vm.folder, *config, {}})) {
        return fail(ErrorCode::WrongState, i18n("%1 is running. Stop it first.", config->name));
    }
    if (const Status whole = Snapshots::checkFinished(vm.folder); !whole) {
        return whole;
    }
    if (const Status installed = UnattendedInstall::checkReady(vm.folder, config->name); !installed) {
        return installed;
    }
    if (const Status taken = FirstStart::checkTaken(vm.folder, config->name); !taken) {
        return taken;
    }
    config->isTemplate = toTemplate;
    if (toTemplate) {
        config->lifecycle.autostart = false;
    }
    return VmStore::saveLocked(vm.folder, *config);
}

QStringList advice(const KnownVm &vm)
{
    QStringList texts;
    if (!vm.config) {
        return texts;
    }
    const VmConfig &config = *vm.config;
    if (isWindows(config)) {
        texts.append(
            i18n("Every copy would have the same name and security ID. To avoid that, run this in Microsoft Windows first, which also turns it off: %1",
                 Sysprep + u" /generalize /oobe /shutdown"_s));
    } else {
        texts.append(i18n(
            "Every copy would have the same machine ID, so it can get the same address from a DHCP server. To avoid that, run this in the system as root: %1",
            u"truncate -s 0 /etc/machine-id"_s));
        texts.append(
            i18n("Every copy would have the same SSH host keys, by which others recognise it. Remove them as root, and make sure that the system makes new "
                 "ones at its "
                 "start: %1",
                 u"rm /etc/ssh/ssh_host_*"_s));
        texts.append(i18n("Every copy would have the same host name."));
    }
    if (CommandLine::needsDiskKey(config)) {
        texts.append(i18n("The disks are encrypted. Every copy has the same password until you change it."));
    }
    if (const QString obstacle = VmCopy::preview(vm).linkObstacle; !obstacle.isEmpty()) {
        texts.append(i18n("New virtual machines get complete copies of the disks: %1", obstacle));
    }
    return texts;
}

bool isWindows(const VmConfig &config)
{
    const std::optional<OsEntry> system = OsList::find(config.os);
    return system && system->family == OsFamily::Windows;
}

Status runSysprep(const AgentCall &ask, const std::function<bool()> &isOff, const TaskControl &control, const SysprepTimes &times)
{
    const Result<QJsonValue> system = ask(u"guest-get-osinfo"_s, {});
    if (!system) {
        return fail(ErrorCode::WrongState,
                    i18n("The guest agent does not answer. Run this in Microsoft Windows instead, and make the template when it is off: %1",
                         Sysprep + u" /generalize /oobe /shutdown"_s),
                    {system.error().fullText()});
    }
    if (system->toObject().value("id"_L1).toString() != "mswindows"_L1) {
        return fail(ErrorCode::WrongState, i18n("The guest is not Microsoft Windows."));
    }
    if (const Status decrypted = decrypt(ask, isOff, control, times); !decrypted) {
        return decrypted;
    }
    // Quiet, because otherwise it shows a failure in a window and waits.
    const Result<QJsonValue> started =
        ask(u"guest-exec"_s,
            {{u"path"_s, QString(Sysprep)}, {u"arg"_s, QJsonArray{u"/generalize"_s, u"/oobe"_s, u"/shutdown"_s, u"/quiet"_s}}, {u"capture-output"_s, false}});
    if (!started) {
        return fail(ErrorCode::Failure, i18n("The guest agent could not start sysprep."), {started.error().fullText()});
    }
    const QJsonValue process = started->toObject().value("pid"_L1);
    std::optional<QDeadlineTimer> ended;
    const QDeadlineTimer limit(times.limitMs);
    while (!isOff()) {
        if (control.isCancelled()) {
            return fail(ErrorCode::Cancelled, i18n("sysprep goes on in the guest and turns it off. It was not made a template."));
        }
        if (ended && ended->hasExpired()) {
            return sysprepFailed(i18n("It ended, but the guest was not turned off."));
        }
        QThread::msleep(static_cast<unsigned long>(times.pollMs));
        if (ended) {
            continue;
        }
        if (limit.hasExpired()) {
            return sysprepFailed(i18n("It did not end in time."));
        }
        // No answer is no failure: the guest can be busy, or on its way down.
        const Result<QJsonValue> state = ask(u"guest-exec-status"_s, {{u"pid"_s, process}});
        if (!state && state.error().code == ErrorCode::Failure) {
            // The agent answers, but does not know it.
            return sysprepFailed(i18n("The guest started again before it ended."));
        }
        if (!state || !state->toObject().value("exited"_L1).toBool()) {
            continue;
        }
        if (const int code = state->toObject().value("exitcode"_L1).toInt(); code != 0) {
            return sysprepFailed(i18n("Exit code %1", code));
        }
        ended = QDeadlineTimer(times.offMs);
    }
    return {};
}

Status prepareAndChange(const KnownVm &vm, const TaskControl &control)
{
    if (!vm.config) {
        return fail(ErrorCode::InvalidConfig, i18n("The configuration of this virtual machine cannot be read."));
    }
    const Result<QString> runtimeDir = Paths::runtimeDir(vm.config->uuid);
    if (!runtimeDir) {
        return fail(runtimeDir.error());
    }
    // A connection for each question, because others ask the agent too.
    const auto ask = [socket = CommandLine::guestAgentSocket(*runtimeDir)](const QString &command, const QJsonObject &arguments) -> Result<QJsonValue> {
        Result<QemuGuestAgent> agent = QemuGuestAgent::connectTo(socket);
        return agent ? agent->execute(command, arguments) : fail(agent.error());
    };
    const auto isOff = [&vm] {
        return !VmManager::isRunningFromFolder(vm);
    };
    if (isOff()) {
        return fail(ErrorCode::WrongState, i18n("%1 is not running.", vm.config->name));
    }
    if (const Status prepared = runSysprep(ask, isOff, control); !prepared) {
        return prepared;
    }
    return change(vm, true);
}

Status checkNoTemplate(const VmConfig &config)
{
    if (!config.isTemplate) {
        return {};
    }
    return fail(ErrorCode::WrongState, i18n("%1 is a template. Make a virtual machine from it, or turn it back into a virtual machine.", config.name));
}

} // namespace PlasmaVm::Templates
