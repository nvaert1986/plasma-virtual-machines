// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "util/paths.h"

#include "pvm_buildconfig.h"

#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

#include <unistd.h>

using namespace Qt::StringLiterals;

namespace PlasmaVm::Paths
{

namespace
{

const QString AppDirName = u"plasma-virtual-machines"_s;

QString envOverride(const char *variable)
{
    return qEnvironmentVariable(variable);
}

/// Resolution order: environment override (used as given, even when it does not exist,
/// so a test can point at a missing program), then the search path.
QString findProgram(const char *variable, const QString &name)
{
    if (qEnvironmentVariableIsSet(variable)) {
        const QString overridden = envOverride(variable);
        return QFileInfo(overridden).isExecutable() ? overridden : QString();
    }
    return QStandardPaths::findExecutable(name);
}

QString installedOrOverride(const char *variable, const QString &installedPath)
{
    if (qEnvironmentVariableIsSet(variable)) {
        const QString overridden = envOverride(variable);
        return QFileInfo(overridden).isExecutable() ? overridden : QString();
    }
#ifdef PVM_BUILD_BIN_DIR
    // A program that was started in the build folder uses what was built with it (POL-5).
    static const bool inBuildFolder =
        QFileInfo(QFile::symLinkTarget(u"/proc/self/exe"_s)).path() == QFileInfo(QStringLiteral(PVM_BUILD_BIN_DIR)).canonicalFilePath();
    if (const QString built = QStringLiteral(PVM_BUILD_BIN_DIR "/") + QFileInfo(installedPath).fileName(); inBuildFolder && QFileInfo(built).isExecutable()) {
        return built;
    }
#endif
    return QFileInfo(installedPath).isExecutable() ? installedPath : QString();
}

} // namespace

QString configDir()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)).filePath(AppDirName);
}

QString stateDir()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation)).filePath(AppDirName);
}

QString cacheDir()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation)).filePath(AppDirName);
}

QString defaultLocation()
{
    return QDir(QDir::homePath()).filePath(u"VM"_s);
}

Result<QString> runtimeBaseDir()
{
    // Deliberately not QStandardPaths::RuntimeLocation: that silently invents a directory
    // under /tmp when XDG_RUNTIME_DIR is unset, and systemd user units need the real one.
    const QString base = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (base.isEmpty() || !QFileInfo(base).isDir()) {
        return fail(ErrorCode::Preflight,
                    i18n("No runtime directory is available (XDG_RUNTIME_DIR is not set). "
                         "Log in through a normal session, not through su."));
    }
    return QDir(base).filePath(AppDirName);
}

Result<QString> runtimeDir(const QUuid &uuid)
{
    const Result<QString> base = runtimeBaseDir();
    if (!base) {
        return fail(base.error());
    }
    return QDir(*base).filePath(uuidText(uuid));
}

QString uuidText(const QUuid &uuid)
{
    return uuid.toString(QUuid::WithoutBraces);
}

QString unitPrefix()
{
    const QString overridden = qEnvironmentVariable("PLASMA_VM_UNIT_PREFIX");
    return overridden.isEmpty() ? u"plasma-vm-"_s : overridden;
}

QString unitName(const QUuid &uuid)
{
    return unitPrefix() + uuidText(uuid) + u".service"_s;
}

QString sleepUnitName()
{
    return unitPrefix() + u"sleep.service"_s;
}

QString networkUnitName(const QString &network)
{
    return unitPrefix() + u"net-"_s + network + u".service"_s;
}

QString cardUnitName(const QUuid &uuid, const QString &nicId)
{
    return unitPrefix() + u"card-"_s + uuidText(uuid) + u'-' + nicId + u".service"_s;
}

QString qemuBinary()
{
    return findProgram("PLASMA_VM_QEMU", u"qemu-system-x86_64"_s);
}

QString qemuImgBinary()
{
    return findProgram("PLASMA_VM_QEMU_IMG", u"qemu-img"_s);
}

QString nbdBinary()
{
    return findProgram("PLASMA_VM_QEMU_NBD", u"qemu-nbd"_s);
}

QString storageDaemonBinary()
{
    return findProgram("PLASMA_VM_STORAGE_DAEMON", u"qemu-storage-daemon"_s);
}

QString passtBinary()
{
    return findProgram("PLASMA_VM_PASST", u"passt"_s);
}

QString swtpmBinary()
{
    return findProgram("PLASMA_VM_SWTPM", u"swtpm"_s);
}

QString remoteViewer()
{
    return findProgram("PLASMA_VM_REMOTE_VIEWER", u"remote-viewer"_s);
}

QString memoryBlockDir()
{
    const QString chosen = qEnvironmentVariable("PLASMA_VM_MEMORY_BLOCK_DIR");
    return chosen.isEmpty() ? u"/dev/shm/plasma-vm-%1"_s.arg(getuid()) : chosen;
}

QString vsockDevice()
{
    const QString chosen = qEnvironmentVariable("PLASMA_VM_VSOCK_DEVICE");
    return chosen.isEmpty() ? u"/dev/vhost-vsock"_s : chosen;
}

QString virtiofsdBinary()
{
    if (qEnvironmentVariableIsSet("PLASMA_VM_VIRTIOFSD")) {
        return installedOrOverride("PLASMA_VM_VIRTIOFSD", QString());
    }
    for (const QString &folder : {u"/usr/libexec"_s, u"/usr/lib"_s, u"/usr/lib/qemu"_s, u"/usr/bin"_s, u"/usr/local/libexec"_s}) {
        const QString path = folder + u"/virtiofsd"_s;
        if (QFileInfo(path).isFile()) {
            return path;
        }
    }
    return {};
}

QString switchBinary()
{
    return installedOrOverride("PLASMA_VM_SWITCH", QStringLiteral(PVM_INSTALL_LIBEXECDIR "/plasma-vm-switch"));
}

QString setupBinary()
{
    return installedOrOverride("PLASMA_VM_SETUP", QStringLiteral(PVM_INSTALL_LIBEXECDIR "/plasma-vm-setup"));
}

QString pkexecBinary()
{
    return qEnvironmentVariableIsSet("PLASMA_VM_PKEXEC") ? qEnvironmentVariable("PLASMA_VM_PKEXEC") : u"pkexec"_s;
}

QString systemctl()
{
    return qEnvironmentVariableIsSet("PLASMA_VM_SYSTEMCTL") ? qEnvironmentVariable("PLASMA_VM_SYSTEMCTL") : u"systemctl"_s;
}

QString networkManagerTool()
{
    return qEnvironmentVariableIsSet("PLASMA_VM_NMCLI") ? qEnvironmentVariable("PLASMA_VM_NMCLI") : QStandardPaths::findExecutable(u"nmcli"_s);
}

QString bridgeHelper()
{
    if (qEnvironmentVariableIsSet("PLASMA_VM_BRIDGE_HELPER")) {
        return installedOrOverride("PLASMA_VM_BRIDGE_HELPER", QString());
    }
    for (const QString &folder : {u"/usr/libexec"_s, u"/usr/lib/qemu"_s, u"/usr/lib"_s, u"/usr/local/libexec"_s}) {
        const QString path = folder + u"/qemu-bridge-helper"_s;
        if (QFileInfo(path).isFile()) {
            return path;
        }
    }
    return {};
}

QString launcherBinary()
{
    return installedOrOverride("PLASMA_VM_LAUNCHER", QStringLiteral(PVM_INSTALL_LIBEXECDIR "/plasma-vm-launch"));
}

QString applicationBinary()
{
    return installedOrOverride("PLASMA_VM_APPLICATION", QStringLiteral(PVM_INSTALL_BINDIR "/plasma-virtual-machines"));
}

QString cliBinary()
{
    return installedOrOverride("PLASMA_VM_CLI", QStringLiteral(PVM_INSTALL_BINDIR "/plasma-vm"));
}

} // namespace PlasmaVm::Paths
