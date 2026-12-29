// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lifecycle/guestcommand.h"

#include "lifecycle/vmcontrol.h"
#include "manage/copytools.h"
#include "qemu/commandline.h"
#include "qmp/qemuguestagent.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QThread>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm::GuestCommand
{

namespace
{

/// The agent keeps at most 16 MiB of the output and of the errors, which becomes a third more on its way.
constexpr qsizetype MaxAnswerBytes = 48LL * 1024 * 1024;
constexpr int AnswerMs = 10000;
constexpr unsigned long FirstPauseMs = 50;
constexpr unsigned long LongestPauseMs = 1000;

Error explained(const Error &error)
{
    // The words of the agent itself, for a command that is switched off or that it does not have.
    if (error.code != ErrorCode::Failure || !error.message.contains("guest-exec"_L1)) {
        return error;
    }
    return Error{ErrorCode::WrongState,
                 i18n("The guest does not allow commands from outside."),
                 {i18n("Fedora and systems like it switch this off. In the guest, add guest-exec and guest-exec-status to the list of allowed commands in "
                       "/etc/sysconfig/qemu-ga, and then run: systemctl restart qemu-guest-agent"),
                  error.message}};
}

Result<QString> socketOf(const KnownVm &vm)
{
    const VmConfig &config = vm.validConfig();
    const Result<VmState> state = VmControl::state(config);
    if (!state) {
        return fail(state.error());
    }
    if (*state != VmState::Running) {
        return fail(ErrorCode::WrongState, i18n("%1 is not running.", config.name));
    }
    const Result<QString> runtimeDir = Paths::runtimeDir(config.uuid);
    if (!runtimeDir) {
        return fail(runtimeDir.error());
    }
    QString path = CommandLine::guestAgentSocket(*runtimeDir);
    if (!QFileInfo::exists(path)) {
        return fail(ErrorCode::WrongState,
                    i18n("%1 runs without the QEMU guest agent.", config.name),
                    {i18n("Switch it on in the settings, install qemu-guest-agent in the guest, and start the virtual machine again.")});
    }
    return path;
}

QByteArray bytesOf(const QJsonObject &status, QLatin1StringView key, bool &isCut)
{
    QByteArray bytes = QByteArray::fromBase64(status.value(key).toString().toLatin1());
    if (bytes.size() > MaxOutputBytes) {
        bytes.truncate(MaxOutputBytes);
        isCut = true;
    }
    return bytes;
}

} // namespace

Result<std::optional<Outcome>> parseStatus(const QJsonValue &value)
{
    const QJsonObject status = value.toObject();
    if (!status.value("exited"_L1).isBool()) {
        return fail(ErrorCode::Protocol, i18n("The guest agent sent something that is no answer."));
    }
    if (!status.value("exited"_L1).toBool()) {
        return std::optional<Outcome>();
    }
    Outcome outcome;
    outcome.exitCode = status.value("exitcode"_L1).toInt();
    if (status.contains("signal"_L1)) {
        outcome.signal = status.value("signal"_L1).toInt();
    }
    outcome.isCut = status.value("out-truncated"_L1).toBool() || status.value("err-truncated"_L1).toBool();
    outcome.output = bytesOf(status, "out-data"_L1, outcome.isCut);
    outcome.errors = bytesOf(status, "err-data"_L1, outcome.isCut);
    return std::optional(outcome);
}

Result<Outcome> runAt(const QString &socketPath, const QString &program, const QStringList &arguments, const TaskControl &control)
{
    const auto ask = [&socketPath](const QString &command, const QJsonObject &with, qsizetype maxBytes) -> Result<QJsonValue> {
        // A connection for each question, so that others can ask something while the command runs.
        Result<QemuGuestAgent> agent = QemuGuestAgent::connectTo(socketPath);
        return agent ? agent->execute(command, with, AnswerMs, maxBytes) : fail(agent.error());
    };
    const Result<QJsonValue> started = ask(u"guest-exec"_s,
                                           {{u"path"_s, program}, {u"arg"_s, QJsonArray::fromStringList(arguments)}, {u"capture-output"_s, true}},
                                           QemuGuestAgent::MaxReplyBytes);
    if (!started) {
        return fail(explained(started.error()));
    }
    const QJsonValue pid = started->toObject().value("pid"_L1);
    if (!pid.isDouble()) {
        return fail(ErrorCode::Protocol, i18n("The guest agent sent something that is no answer."));
    }
    int missed = 0;
    for (unsigned long pause = FirstPauseMs;; pause = std::min(pause * 2, LongestPauseMs)) {
        if (control.isCancelled()) {
            return fail(cancelledError());
        }
        QThread::msleep(pause);
        const Result<QJsonValue> value = ask(u"guest-exec-status"_s, {{u"pid"_s, pid}}, MaxAnswerBytes);
        if (!value) {
            // Somebody else has the only connection now and then.
            if (value.error().code == ErrorCode::Timeout && ++missed < 5) {
                continue;
            }
            return fail(explained(value.error()));
        }
        missed = 0;
        const Result<std::optional<Outcome>> outcome = parseStatus(*value);
        if (!outcome) {
            return fail(outcome.error());
        }
        if (outcome->has_value()) {
            return **outcome;
        }
    }
}

Result<Outcome> run(const KnownVm &vm, const QString &program, const QStringList &arguments, const TaskControl &control)
{
    const Result<QString> path = socketOf(vm);
    return path ? runAt(*path, program, arguments, control) : fail(path.error());
}

Result<Outcome> runLine(const KnownVm &vm, const QString &line, const TaskControl &control)
{
    const Result<QString> path = socketOf(vm);
    if (!path) {
        return fail(path.error());
    }
    bool isWindows = vm.validConfig().os.startsWith("windows"_L1);
    if (Result<QemuGuestAgent> agent = QemuGuestAgent::connectTo(*path)) {
        // The guest knows better than its settings, when it tells.
        if (const Result<QJsonValue> system = agent->execute(u"guest-get-osinfo"_s)) {
            isWindows = system->toObject().value("id"_L1).toString() == "mswindows"_L1;
        }
    } else {
        return fail(agent.error());
    }
    return isWindows ? runAt(*path, u"cmd.exe"_s, {u"/c"_s, line}, control) : runAt(*path, u"/bin/sh"_s, {u"-c"_s, line}, control);
}

QString readable(const QByteArray &output)
{
    const QString text = QString::fromUtf8(output);
    QString result;
    result.reserve(text.size());
    // Nothing after the end.
    const auto codeAt = [&text](qsizetype at) {
        return at < text.size() ? text.at(at).unicode() : u'\0';
    };
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar character = text.at(i);
        const char16_t code = character.unicode();
        if (code == 0x1b) {
            const char16_t kind = codeAt(i + 1);
            if (kind == u'[') {
                // Up to the letter that ends it.
                for (i += 2; i < text.size() && (codeAt(i) < 0x40 || codeAt(i) > 0x7e) && codeAt(i) != u'\n'; ++i) { }
                if (codeAt(i) == u'\n') {
                    --i;
                }
            } else if (kind == u']') {
                // The title of a terminal and the like: up to a bell, an escape or the end of the line.
                for (i += 2; i < text.size() && codeAt(i) != 0x07 && codeAt(i) != 0x1b && codeAt(i) != u'\n'; ++i) { }
                if (codeAt(i) == 0x1b && codeAt(i + 1) == u'\\') {
                    ++i;
                } else if (i < text.size() && codeAt(i) != 0x07) {
                    --i;
                }
            }
            continue;
        }
        // Text that runs the other way can hide what it says.
        const bool isDirection = (code >= 0x202a && code <= 0x202e) || (code >= 0x2066 && code <= 0x2069);
        if (code == u'\n' || code == u'\t' || (character.category() != QChar::Other_Control && !isDirection)) {
            result += character;
        }
    }
    return result;
}

} // namespace PlasmaVm::GuestCommand
