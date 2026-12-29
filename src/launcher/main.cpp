// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// plasma-vm-launch: executes a launch plan inside the VM's systemd unit.
//
// It starts each helper program in order, waits until it is ready, and then replaces
// itself with QEMU. QEMU thereby becomes the main process of the unit, and the helpers
// stay in the unit's control group, so they end with it (LIFE-3).
//
// With --agent-relay it is one of those helpers itself, see agentrelay.h.
//
// Helpers are not started from the unit's ExecStartPre because systemd kills whatever
// such a command leaves running before the main process starts.

#include "host/bridgeattach.h"
#include "host/diskaccess.h"
#include "host/hostsetup.h"
#include "launcher/agentrelay.h"
#include "lifecycle/launchplan.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QString>
#include <QThread>

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace PlasmaVm;

namespace
{

// Exit codes, so the journal and the start sequence can tell the steps apart.
constexpr int ExitUsage = 64;
constexpr int ExitBadPlan = 65;
constexpr int ExitHelperFailed = 70;
constexpr int ExitExecFailed = 126;

constexpr int HelperReadyTimeoutMs = 15000;

void say(const QString &text)
{
    const QByteArray line = "plasma-vm-launch: " + text.toLocal8Bit() + '\n';
    (void)std::fputs(line.constData(), stderr);
}

/// Program and arguments as the null-terminated array the exec functions need. The byte
/// arrays own the strings; the pointer vector refers into them.
struct Argv {
    QList<QByteArray> storage;
    std::vector<char *> pointers;

    Argv(const QString &program, const QStringList &arguments)
    {
        storage.reserve(arguments.size() + 1);
        storage.append(QFile::encodeName(program));
        for (const QString &argument : arguments) {
            storage.append(argument.toLocal8Bit());
        }
        pointers.reserve(static_cast<std::size_t>(storage.size()) + 1);
        for (QByteArray &entry : storage) {
            pointers.push_back(entry.data());
        }
        pointers.push_back(nullptr);
    }
};

/// Prints the end of a helper's log file, which is where its reason for failing is.
void showLogTail(const QString &logFile)
{
    if (logFile.isEmpty()) {
        return;
    }
    QFile file(logFile);
    if (!file.open(QIODevice::ReadOnly)) {
        return;
    }
    constexpr qint64 TailBytes = 2048;
    if (file.size() > TailBytes) {
        file.seek(file.size() - TailBytes);
    }
    const QList<QByteArray> lines = file.readAll().split('\n');
    for (const QByteArray &line : lines) {
        if (!line.trimmed().isEmpty()) {
            say(QString::fromLocal8Bit(line));
        }
    }
}

/// Starts one helper and waits until it is ready. Returns true on success.
bool startHelper(const HelperCommand &helper)
{
    Argv argv(helper.program, helper.arguments);

    const pid_t child = ::fork();
    if (child < 0) {
        say(QStringLiteral("%1: cannot fork: %2").arg(helper.name, QString::fromLocal8Bit(std::strerror(errno))));
        return false;
    }
    if (child == 0) {
        if (!helper.daemonizes) {
            // Detach a helper that stays in the foreground, so that it is not a child
            // of QEMU after the exec below: fork once more and let the middle process end.
            const pid_t grandchild = ::fork();
            if (grandchild < 0) {
                ::_exit(ExitExecFailed);
            }
            if (grandchild > 0) {
                ::_exit(0);
            }
            ::setsid();
        }
        ::execv(argv.pointers.front(), argv.pointers.data());
        ::_exit(ExitExecFailed);
    }

    int status = 0;
    while (::waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) {
            say(QStringLiteral("%1: cannot wait for the program").arg(helper.name));
            return false;
        }
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        if (WIFEXITED(status) && WEXITSTATUS(status) == ExitExecFailed) {
            say(QStringLiteral("%1: %2 could not be executed").arg(helper.name, helper.program));
        } else {
            say(QStringLiteral("%1: %2 failed to start").arg(helper.name, helper.program));
        }
        showLogTail(helper.logFile);
        return false;
    }

    if (!helper.readySocket.isEmpty()) {
        const QDeadlineTimer deadline(HelperReadyTimeoutMs);
        while (!QFileInfo::exists(helper.readySocket)) {
            if (deadline.hasExpired()) {
                say(QStringLiteral("%1: not ready after %2 seconds").arg(helper.name).arg(HelperReadyTimeoutMs / 1000));
                showLogTail(helper.logFile);
                return false;
            }
            QThread::msleep(20);
        }
    }
    return true;
}

/// Gives an open file the number that QEMU expects it on.
bool moveTo(int file, int number)
{
    if (file >= 0 && file == number) {
        return ::fcntl(file, F_SETFD, 0) == 0;
    }
    // The copy stays open when QEMU is executed, the original does not.
    const bool moved = file >= 0 && ::dup2(file, number) == number;
    if (file >= 0) {
        ::close(file);
    }
    return moved;
}

/// Opens a place on a bridge and gives it the number that the command line of QEMU names.
bool openBridgePort(const QString &program, const BridgePort &port)
{
    const QString name = QStringLiteral("%1 (bridge %2)").arg(port.nicId, port.bridge);
    const Result<int> file = attachToBridge(program, port.bridge);
    if (!file) {
        say(QStringLiteral("%1: %2").arg(name, file.error().message));
        return false;
    }
    if (!moveTo(*file, port.tapFd)) {
        say(QStringLiteral("%1: %2 did not attach it").arg(name, program));
        return false;
    }
    if (port.vhostFd >= 0 && !moveTo(::open("/dev/vhost-net", O_RDWR | O_CLOEXEC), port.vhostFd)) {
        say(QStringLiteral("%1: cannot open /dev/vhost-net").arg(name));
        return false;
    }
    return true;
}

/// Lets UDisks open a whole disk, and gives it the number that the command line of QEMU names.
bool openPhysicalDisk(const PhysicalDiskFile &disk)
{
    const Result<int> file = DiskAccess::open(disk);
    if (!file) {
        say(QStringLiteral("%1 (%2): %3").arg(disk.diskId, disk.device, file.error().fullText()));
        return false;
    }
    if (!moveTo(*file, disk.fd)) {
        say(QStringLiteral("%1 (%2): cannot pass on the open disk").arg(disk.diskId, disk.device));
        return false;
    }
    return true;
}

/// Lets an administrator give the cards of this computer, and puts the parts that were chosen on the command line (CARD-12).
bool takeCards(const LaunchPlan &plan, QStringList *arguments)
{
    const Result<QStringList> given = HostSetup::takeCards(plan.cards, plan.lockedMiB);
    if (!given) {
        say(given.error().fullText());
        return false;
    }
    for (qsizetype i = 0; i < plan.cards.size(); ++i) {
        const QString name = QStringLiteral("host=") + CommandLine::partPlaceholder(plan.cards.at(i).cardId);
        for (QString &argument : *arguments) {
            if (argument.startsWith(QLatin1StringView("vfio-pci,"))) {
                argument.replace(name, QStringLiteral("host=") + given->at(i));
            }
        }
    }
    return true;
}

/// Keeps the password of the encrypted disks for QEMU. It is not read here, and no helper gets it.
bool keepDiskKey(int number)
{
    struct stat type = {};
    if (::fstat(STDIN_FILENO, &type) != 0 || !S_ISFIFO(type.st_mode)) {
        return false;
    }
    if (::dup3(STDIN_FILENO, number, O_CLOEXEC) != number) {
        return false;
    }
    const int nothing = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
    const bool replaced = nothing >= 0 && ::dup2(nothing, STDIN_FILENO) == STDIN_FILENO;
    ::close(nothing);
    return replaced;
}

/// Makes QEMU do without io_uring, as if the kernel did not have it.
///
/// Since version 10.2 the main loop of QEMU is built on it, and can then miss that it has work
/// to do: it sleeps on until something unrelated wakes it. Floppies become many times slower
/// and commands to the TPM get lost (https://gitlab.com/qemu-project/qemu/-/work_items/4581,
/// not solved in 11.1.1). Without io_uring QEMU uses the method of the versions before.
bool denyIoUring()
{
    std::array<sock_filter, 4> filter{{
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(seccomp_data, nr)),
        // This call has the same number on every architecture.
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_io_uring_setup, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ENOSYS),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    }};
    const sock_fprog program{static_cast<unsigned short>(filter.size()), filter.data()};
    // The first call is a condition for the second one. QEMU's own sandbox does the same.
    return ::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 && ::prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program) == 0;
}

} // namespace

int main(int argc, char **argv)
{
    if (argc == 4 && std::strcmp(argv[1], "--agent-relay") == 0) {
        const int result = runAgentRelay(argv[2], argv[3]);
        if (result != 0) {
            say(QStringLiteral("cannot listen on %1: %2").arg(QFile::decodeName(argv[3]), QString::fromLocal8Bit(std::strerror(errno))));
        }
        return result;
    }
    if (argc != 2) {
        say(QStringLiteral("usage: plasma-vm-launch <launch plan file>"));
        return ExitUsage;
    }
    // For D-Bus.
    const QCoreApplication application(argc, argv);
    const QString planPath = QFile::decodeName(argv[1]);
    QFile planFile(planPath);
    if (!planFile.open(QIODevice::ReadOnly)) {
        say(QStringLiteral("cannot read %1").arg(planPath));
        return ExitBadPlan;
    }
    const QByteArray data = planFile.read(MaxPlanBytes + 1);
    planFile.close();
    const Result<LaunchPlan> plan = LaunchPlan::fromJson(data);
    if (!plan) {
        say(plan.error().fullText());
        return ExitBadPlan;
    }

    if (plan->diskKeyFd >= 0 && !keepDiskKey(plan->diskKeyFd)) {
        say(QStringLiteral("the password of the encrypted disks was not given"));
        return ExitUsage;
    }

    for (const HelperCommand &helper : plan->helpers) {
        if (!startHelper(helper)) {
            return ExitHelperFailed;
        }
    }

    // Before denyIoUring(), after which no program gets more rights than this one has (NET-11).
    for (const BridgePort &port : plan->bridgePorts) {
        if (!openBridgePort(plan->bridgeHelper, port)) {
            return ExitHelperFailed;
        }
    }

    for (const PhysicalDiskFile &disk : plan->physicalDisks) {
        if (!openPhysicalDisk(disk)) {
            return ExitHelperFailed;
        }
    }

    QStringList qemuArguments = plan->qemuArguments;
    if (!plan->cards.isEmpty() && !takeCards(*plan, &qemuArguments)) {
        return ExitHelperFailed;
    }

    // The name of the VM in the volume settings of the desktop (SND-5). QEMU has no option for all of it.
    if (!plan->streamProperties.isEmpty()) {
        qputenv("PIPEWIRE_PROPS", plan->streamProperties.toUtf8());
    }

    if (plan->diskKeyFd >= 0) {
        (void)::fcntl(plan->diskKeyFd, F_SETFD, 0);
    }

    Argv qemu(plan->qemuProgram, qemuArguments);
    if (!denyIoUring()) {
        // Slower at times, but it works.
        say(QStringLiteral("cannot keep QEMU from using io_uring: %1").arg(QString::fromLocal8Bit(std::strerror(errno))));
    }
    ::execv(qemu.pointers.front(), qemu.pointers.data());
    say(QStringLiteral("cannot execute %1: %2").arg(plan->qemuProgram, QString::fromLocal8Bit(std::strerror(errno))));
    return ExitExecFailed;
}
