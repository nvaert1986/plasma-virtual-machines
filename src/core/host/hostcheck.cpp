// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "host/hostcheck.h"

#include "config/hardware.h"
#include "config/vmstore.h"
#include "firmware/uefiimages.h"
#include "host/hostcards.h"
#include "host/hostnetwork.h"
#include "host/hostuse.h"
#include "host/physicaldisks.h"
#include "host/processor.h"
#include "lifecycle/systemd.h"
#include "manage/sharedimages.h"
#include "qemu/commandline.h"
#include "qemu/qemuimg.h"
#include "util/paths.h"

#include <KLocalizedString>

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <pwd.h>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace PlasmaVm::HostCheck
{

namespace
{

CheckResult result(const QString &id, const QString &title, CheckLevel level, const QString &message, const QString &fix = {})
{
    return CheckResult{id, title, level, message, fix};
}

QString currentUserName()
{
    const passwd *entry = ::getpwuid(::getuid());
    return entry != nullptr ? QString::fromLocal8Bit(entry->pw_name) : QString();
}

QString kvmDevice()
{
    const QString overridden = qEnvironmentVariable("PLASMA_VM_KVM_DEVICE");
    return overridden.isEmpty() ? u"/dev/kvm"_s : overridden;
}

/// Host shutdown gives a user manager about two minutes to stop.
constexpr int SafeShutdownTimeoutSec = 100;

} // namespace

QString levelName(CheckLevel level)
{
    switch (level) {
    case CheckLevel::Ok:
        return u"ok"_s;
    case CheckLevel::Info:
        return u"info"_s;
    case CheckLevel::Warning:
        return u"warning"_s;
    case CheckLevel::Error:
        return u"error"_s;
    }
    return {};
}

bool hasErrors(const QList<CheckResult> &results)
{
    return std::ranges::any_of(results, [](const CheckResult &check) {
        return check.level == CheckLevel::Error;
    });
}

CheckResult checkKvm()
{
    const QString title = i18n("Hardware virtualization (KVM)");
    const QString device = kvmDevice();
    const int descriptor = ::open(QFile::encodeName(device).constData(), O_RDWR | O_CLOEXEC);
    if (descriptor >= 0) {
        ::close(descriptor);
        return result(u"kvm"_s, title, CheckLevel::Ok, i18n("%1 is available.", device));
    }
    const int error = errno;
    if (error == ENOENT) {
        return result(u"kvm"_s,
                      title,
                      CheckLevel::Error,
                      i18n("%1 does not exist.", device),
                      i18n("Load the kvm_intel or kvm_amd kernel module, and check that virtualization is enabled in the firmware setup of this computer."));
    }
    if (error == EACCES || error == EPERM) {
        return result(u"kvm"_s,
                      title,
                      CheckLevel::Error,
                      i18n("Your user account may not use %1.", device),
                      i18n("Add your account to the kvm group (as root: gpasswd -a %1 kvm), then log out and in again.", currentUserName()));
    }
    return result(u"kvm"_s, title, CheckLevel::Error, i18n("%1 cannot be opened.", device), i18n("Check the permissions of the device."));
}

CheckResult checkRuntimeDir()
{
    const QString title = i18n("Runtime directory");
    const Result<QString> base = Paths::runtimeBaseDir();
    if (!base) {
        return result(u"runtime-dir"_s, title, CheckLevel::Error, base.error().message, i18n("Log in through a normal desktop or SSH session."));
    }
    return result(u"runtime-dir"_s, title, CheckLevel::Ok, i18n("%1 is available.", *base));
}

CheckResult checkSystemd()
{
    const QString title = i18n("systemd user manager");
    const Status available = Systemd::available();
    if (!available) {
        return result(u"systemd"_s,
                      title,
                      CheckLevel::Error,
                      available.error().message,
                      i18n("Virtual machines run in systemd user units. Log in through a normal session so that your user manager is running."));
    }
    return result(u"systemd"_s, title, CheckLevel::Ok, i18n("The user manager is reachable."));
}

CheckResult checkQemu(std::optional<QemuInfo> *info)
{
    const QString title = i18n("QEMU");
    const QString binary = Paths::qemuBinary();
    if (binary.isEmpty()) {
        return result(u"qemu"_s, title, CheckLevel::Error, i18n("qemu-system-x86_64 was not found."), i18n("Install QEMU with the x86_64 system emulator."));
    }
    const Result<QemuInfo> probed = QemuProbe::cached(binary);
    if (!probed) {
        return result(u"qemu"_s, title, CheckLevel::Error, probed.error().fullText(), i18n("Check that %1 runs: %1 --version", binary));
    }
    if (probed->version < QemuProbe::minimumVersion()) {
        return result(u"qemu"_s,
                      title,
                      CheckLevel::Error,
                      i18n("Version %1 is installed; at least %2 is needed.", probed->version.toString(), QemuProbe::minimumVersion().toString()),
                      i18n("Install a newer QEMU."));
    }
    if (info != nullptr) {
        *info = *probed;
    }
    if (probed->newestMachine(Chipset::Q35).isEmpty()) {
        return result(u"qemu"_s,
                      title,
                      CheckLevel::Error,
                      i18n("This QEMU offers no q35 machine type."),
                      i18n("Install QEMU with the x86_64 system emulator."));
    }
    return result(u"qemu"_s, title, CheckLevel::Ok, i18n("Version %1 (%2).", probed->version.toString(), binary));
}

namespace
{

/// Some distributions keep parts of QEMU in packages of their own.
CheckResult checkDisplay(const std::optional<QemuInfo> &qemu)
{
    const QString title = i18n("Screen of the guests");
    if (qemu && !qemu->hasDbusDisplay()) {
        return result(u"display"_s,
                      title,
                      CheckLevel::Error,
                      i18n("This QEMU lacks the D-Bus display, so the window cannot show the screen of a virtual machine."),
                      i18n("Install the D-Bus display of QEMU. In Arch Linux it is in the packages qemu-ui-dbus and qemu-ui-opengl."));
    }
    return result(u"display"_s, title, CheckLevel::Ok, i18n("Available."));
}

} // namespace

bool hasVhostNet()
{
    return QFileInfo(u"/dev/vhost-net"_s).isReadable() && QFileInfo(u"/dev/vhost-net"_s).isWritable();
}

CheckResult checkPasst()
{
    const QString title = i18n("passt (NAT networking)");
    const QString binary = Paths::passtBinary();
    if (binary.isEmpty()) {
        return result(u"passt"_s, title, CheckLevel::Warning, i18n("passt was not found."), i18n("Install passt to give virtual machines NAT networking."));
    }
    return result(u"passt"_s, title, CheckLevel::Ok, binary);
}

CheckResult checkQemuImg()
{
    const QString title = i18n("qemu-img (disk images)");
    const QString binary = Paths::qemuImgBinary();
    if (binary.isEmpty()) {
        return result(u"qemu-img"_s, title, CheckLevel::Error, i18n("qemu-img was not found."), i18n("Install the QEMU tools."));
    }
    return result(u"qemu-img"_s, title, CheckLevel::Ok, binary);
}

CheckResult checkLauncher()
{
    const QString title = i18n("Launcher program");
    if (Paths::launcherBinary().isEmpty() || Paths::cliBinary().isEmpty()) {
        return result(u"launcher"_s,
                      title,
                      CheckLevel::Error,
                      i18n("The application's own helper programs were not found."),
                      i18n("Reinstall the application. When running from a build folder, set PLASMA_VM_LAUNCHER and PLASMA_VM_CLI."));
    }
    return result(u"launcher"_s, title, CheckLevel::Ok, Paths::launcherBinary());
}

CheckResult checkUefi()
{
    const QString title = i18n("UEFI firmware");
    const QList<UefiImage> images = UefiImages::available();
    const QString fix = i18n("Install the UEFI firmware for virtual machines (OVMF, edk2).");
    if (images.isEmpty()) {
        return result(u"uefi"_s, title, CheckLevel::Warning, i18n("No UEFI images were found. Virtual machines can only use BIOS."), fix);
    }
    const auto with = std::ranges::find(images, true, &UefiImage::secureBoot);
    if (with == images.cend()) {
        return result(u"uefi"_s,
                      title,
                      CheckLevel::Warning,
                      i18n("UEFI images were found, but none with Secure Boot and its usual keys, which Microsoft Windows 11 needs."),
                      i18n("Some distributions, such as Arch Linux, leave the keys out. The manual says how to add them, in \"When something fails\"."));
    }
    return result(u"uefi"_s, title, CheckLevel::Ok, i18n("Available, also with Secure Boot (%1).", with->codeFile));
}

CheckResult checkSwtpm()
{
    const QString title = i18n("swtpm (TPM 2.0)");
    const QString binary = Paths::swtpmBinary();
    if (binary.isEmpty()) {
        return result(u"swtpm"_s,
                      title,
                      CheckLevel::Warning,
                      i18n("swtpm was not found."),
                      i18n("Install swtpm to give virtual machines a TPM, which Microsoft Windows 11 needs."));
    }
    return result(u"swtpm"_s, title, CheckLevel::Ok, binary);
}

CheckResult checkVirtiofsd()
{
    const QString title = i18n("virtiofsd (shared folders)");
    const QString binary = Paths::virtiofsdBinary();
    if (binary.isEmpty()) {
        return result(u"virtiofsd"_s,
                      title,
                      CheckLevel::Warning,
                      i18n("virtiofsd was not found."),
                      i18n("Install virtiofsd to share folders of this computer with virtual machines."));
    }
    return result(u"virtiofsd"_s, title, CheckLevel::Ok, binary);
}

bool canPlaySound()
{
    // The same places as PipeWire's own library uses.
    QString folder = qEnvironmentVariable("PIPEWIRE_RUNTIME_DIR");
    if (folder.isEmpty()) {
        folder = qEnvironmentVariable("XDG_RUNTIME_DIR");
    }
    const QString remote = qEnvironmentVariable("PIPEWIRE_REMOTE", u"pipewire-0"_s);
    if (folder.isEmpty() || !QFileInfo::exists(QDir(folder).filePath(remote))) {
        return false;
    }
    const Result<QemuInfo> qemu = QemuProbe::cached(Paths::qemuBinary());
    return qemu && qemu->hasPipeWire();
}

QString soundWarning(const VmConfig &config)
{
    if (config.sound.model == SoundModel::None || config.sound.output != SoundOutput::PipeWire || canPlaySound()) {
        return {};
    }
    return i18n("PipeWire is not available, so this virtual machine starts without sound.");
}

CheckResult checkPipeWire()
{
    const QString title = i18n("PipeWire (sound)");
    if (!canPlaySound()) {
        return result(u"pipewire"_s,
                      title,
                      CheckLevel::Warning,
                      i18n("PipeWire is not running, or the installed QEMU cannot use it. Virtual machines are silent."),
                      i18n("Start PipeWire, and install QEMU with support for it."));
    }
    return result(u"pipewire"_s, title, CheckLevel::Ok, i18n("Available."));
}

namespace
{

/// CARD-5.
CheckResult checkCards()
{
    const QString title = i18n("Cards of this computer for virtual machines");
    if (const std::optional<HostCards::Missing> missing = HostCards::missing(HostUse::thisComputer())) {
        return result(u"cards"_s, title, CheckLevel::Info, i18n("%1 Only needed for giving a PCI card to a virtual machine.", missing->text), missing->advice);
    }
    return result(u"cards"_s, title, CheckLevel::Ok, i18n("Available."));
}

} // namespace

CheckResult checkVsock()
{
    const QString title = i18n("vsock (channel between a guest and this computer)");
    const QFileInfo device(Paths::vsockDevice());
    if (!device.exists()) {
        return result(u"vsock"_s,
                      title,
                      CheckLevel::Info,
                      i18n("%1 does not exist. Only needed for virtual machines with a vsock channel.", device.filePath()),
                      i18n("Build the kernel with CONFIG_VHOST_VSOCK, and load the module vhost_vsock."));
    }
    if (!device.isReadable() || !device.isWritable()) {
        return result(u"vsock"_s,
                      title,
                      CheckLevel::Info,
                      i18n("You may not use %1. Only needed for virtual machines with a vsock channel.", device.filePath()),
                      i18n("Add yourself to the group that owns it, and log in again."));
    }
    return result(u"vsock"_s, title, CheckLevel::Ok, i18n("%1 is available.", device.filePath()));
}

CheckResult checkVhostNet()
{
    const QString title = i18n("vhost-net (faster bridged networking)");
    if (hasVhostNet()) {
        return result(u"vhost-net"_s, title, CheckLevel::Ok, i18n("/dev/vhost-net is available."));
    }
    return result(u"vhost-net"_s,
                  title,
                  CheckLevel::Info,
                  i18n("/dev/vhost-net does not exist or may not be used. Cards on a bridge work without it, but slower."));
}

namespace
{

/// CHK-6.
CheckResult checkBridges()
{
    const QString title = i18n("Network bridges");
    const QStringList names = HostNetwork::bridges();
    if (names.isEmpty()) {
        return result(u"bridges"_s, title, CheckLevel::Info, i18n("This computer has no bridge. NAT and internal networks do not need one."));
    }
    QStringList texts;
    QString fix;
    for (const QString &name : names) {
        const std::optional<bool> allowed = HostNetwork::isAllowed(name);
        texts.append(!allowed ? i18n("%1 (cannot see whether QEMU may use it)", name) : *allowed ? name : i18n("%1 (QEMU may not use it yet)", name));
        if (allowed == false && fix.isEmpty()) {
            fix = i18n("Allow it once: plasma-vm network allow-bridge %1", name);
        }
    }
    return result(u"bridges"_s, title, CheckLevel::Info, texts.join(u", "_s), fix);
}

} // namespace

CheckResult checkLinger()
{
    const QString title = i18n("Lingering");
    const QString user = currentUserName();
    if (!user.isEmpty() && QFileInfo::exists(u"/var/lib/systemd/linger/"_s + user)) {
        return result(u"linger"_s, title, CheckLevel::Info, i18n("Lingering is enabled: virtual machines keep running after you log out."));
    }
    return result(u"linger"_s,
                  title,
                  CheckLevel::Info,
                  i18n("Lingering is not enabled: virtual machines are shut down when your last session ends."),
                  i18n("To keep them running after logout, and to start them at boot: loginctl enable-linger"));
}

QList<CheckResult> runAll()
{
    QList<CheckResult> results;
    std::optional<QemuInfo> qemu;
    results.append(checkQemu(&qemu));
    if (qemu) {
        results.append(checkDisplay(qemu));
    }
    results.append(checkQemuImg());
    results.append(checkKvm());
    results.append(checkRuntimeDir());
    results.append(checkSystemd());
    results.append(checkLauncher());
    results.append(checkPasst());
    results.append(checkUefi());
    results.append(checkSwtpm());
    results.append(checkVirtiofsd());
    results.append(checkPipeWire());
    results.append(checkBridges());
    results.append(checkVhostNet());
    results.append(checkVsock());
    results.append(checkCards());
    results.append(checkLinger());
    return results;
}

namespace
{

/// NET-12.
CheckResult checkBridge(const NicConfig &nic)
{
    const QString id = u"bridge"_s;
    const QString title = i18n("Network card %1", nic.id);
    if (!HostNetwork::isBridge(nic.bridge)) {
        return result(id,
                      title,
                      CheckLevel::Error,
                      HostNetwork::exists(nic.bridge) ? i18n("%1 is not a bridge.", nic.bridge) : i18n("This computer has no bridge named %1.", nic.bridge),
                      i18n("Make the bridge in the network settings of the computer, or connect the card to something else."));
    }
    const QString helper = Paths::bridgeHelper();
    if (helper.isEmpty()) {
        return result(id,
                      title,
                      CheckLevel::Error,
                      i18n("qemu-bridge-helper was not found."),
                      i18n("It is part of QEMU; some distributions have it in a package of its own."));
    }
    if (!HostNetwork::hasRights(helper)) {
        return result(id,
                      title,
                      CheckLevel::Error,
                      i18n("%1 may not be executed, or does not have the right to attach a network card.", helper),
                      i18n("As root: setcap cap_net_admin=ep %1", helper));
    }
    if (HostNetwork::isAllowed(nic.bridge) == false) {
        return result(id,
                      title,
                      CheckLevel::Error,
                      i18n("QEMU may not use the bridge %1 yet.", nic.bridge),
                      i18n("Allow it once, in the settings of the virtual machine or with: plasma-vm network allow-bridge %1", nic.bridge));
    }
    return result(id, title, CheckLevel::Ok, nic.bridge);
}

/// NET-21, NET-22.
CheckResult checkInternalNetwork(const NicConfig &nic, const KnownVm &vm, const QList<KnownVm> &others)
{
    const QString id = u"internal-network"_s;
    const QString title = i18n("Network card %1", nic.id);
    if (Paths::switchBinary().isEmpty()) {
        return result(id,
                      title,
                      CheckLevel::Error,
                      i18n("plasma-vm-switch, a part of this application, was not found."),
                      i18n("Install the application again."));
    }
    for (const KnownVm &other : others) {
        if (!other.config || other.folder == vm.folder) {
            continue;
        }
        for (const NicConfig &card : other.config->nics) {
            if (card.backend == NicBackend::Internal && card.network == nic.network && card.hostInterface != nic.hostInterface) {
                return result(id,
                              title,
                              CheckLevel::Error,
                              i18n("The network %1 has another host interface in the virtual machine %2.", nic.network, other.validConfig().name),
                              i18n("Give all cards in this network the same host interface, or use another network name."));
            }
        }
    }
    if (nic.hostInterface.isEmpty()) {
        return result(id, title, CheckLevel::Ok, nic.network);
    }
    if (!HostNetwork::exists(nic.hostInterface)) {
        return result(id,
                      title,
                      CheckLevel::Error,
                      i18n("This computer has no interface named %1.", nic.hostInterface),
                      i18n("Create it once, in the settings of the virtual machine or with: plasma-vm network create-interface %1", nic.hostInterface));
    }
    if (!HostNetwork::isOwnTap(nic.hostInterface)) {
        return result(id,
                      title,
                      CheckLevel::Error,
                      i18n("%1 is not a TAP interface that belongs to you.", nic.hostInterface),
                      i18n("Choose another name for it, such as vmhost0."));
    }
    return result(id, title, CheckLevel::Ok, nic.network);
}

/// SER-13.
CheckResult checkSerialPort(const SerialConfig &serial, const KnownVm &vm, const QList<KnownVm> &others)
{
    const QString id = u"serial-port"_s;
    const QString title = i18n("Serial port %1", serial.id);
    const QFileInfo device(serial.device);
    if (!device.exists()) {
        return result(id,
                      title,
                      CheckLevel::Error,
                      i18n("%1 does not exist.", serial.device),
                      i18n("Plug in the adapter, or connect the port to something else."));
    }
    if (!device.isReadable() || !device.isWritable()) {
        return result(id,
                      title,
                      CheckLevel::Error,
                      i18n("You may not use %1.", serial.device),
                      i18n("It belongs to the group %1. After becoming a member of it, log in again.", device.group()));
    }
    for (const KnownVm &other : others) {
        if (!other.config || other.folder == vm.folder) {
            continue;
        }
        const Result<QString> runtimeDir = Paths::runtimeDir(other.config->uuid);
        const bool sameDevice = std::ranges::any_of(other.config->serials, [&device](const SerialConfig &port) {
            return port.backend == SerialBackend::Host && QFileInfo(port.device).canonicalFilePath() == device.canonicalFilePath();
        });
        if (sameDevice && runtimeDir && QFileInfo::exists(CommandLine::controlMonitorSocket(*runtimeDir))) {
            return result(id, title, CheckLevel::Error, i18n("%1 is in use by the virtual machine %2.", serial.device, other.validConfig().name));
        }
    }
    return result(id, title, CheckLevel::Ok, serial.device);
}

} // namespace

namespace
{

/// GL-3, GL-5.
QList<CheckResult> accelerationProblems(const VmConfig &config, const std::optional<QemuInfo> &qemu)
{
    if (!config.video.acceleration) {
        return {};
    }
    const QString title = i18n("3D acceleration");
    const QString off = i18n("Or switch it off: plasma-vm set %1 3d off", config.name);
    if (qemu && !qemu->devices.isEmpty() && !qemu->hasDevice(u"virtio-vga-gl"_s)) {
        return {result(u"acceleration"_s,
                       title,
                       CheckLevel::Error,
                       i18n("The installed QEMU was built without OpenGL."),
                       i18n("Install QEMU with OpenGL and virglrenderer.") + u' ' + off)};
    }
    const QList<HostCards::Renderer> renderers = HostCards::renderers(HostUse::thisComputer());
    if (renderers.isEmpty()) {
        return {result(u"acceleration"_s, title, CheckLevel::Error, i18n("This computer has no graphics card that can draw for a virtual machine."), off)};
    }
    const auto chosen =
        config.video.renderCard.isEmpty() ? renderers.begin() : std::ranges::find(renderers, config.video.renderCard, &HostCards::Renderer::address);
    if (chosen == renderers.end()) {
        return {result(u"acceleration"_s,
                       title,
                       CheckLevel::Error,
                       i18n("The graphics card %1 that was chosen for drawing is not there, or cannot draw.", HostCards::shortAddress(config.video.renderCard)),
                       i18n("Use the one of the screen: plasma-vm set %1 3d-card auto", config.name))};
    }
    const QFileInfo node(chosen->node);
    if (HostUse::thisComputer().root == u"/"_s && (!node.isReadable() || !node.isWritable())) {
        return {result(u"acceleration"_s,
                       title,
                       CheckLevel::Error,
                       i18n("You may not use %1, with which the graphics card draws.", chosen->node),
                       i18n("Add yourself to the group that owns it, and log in again."))};
    }
    return {};
}

/// SPC-3, VSK-1, CRD-1.
QList<CheckResult> linkProblems(const KnownVm &vm, const QList<KnownVm> &others)
{
    const VmConfig &config = vm.validConfig();
    QList<CheckResult> problems;
    if (CommandLine::hasOwnSpice(config.extraArgs)) {
        problems.append(result(u"spice"_s,
                               i18n("Extra QEMU arguments"),
                               CheckLevel::Error,
                               i18n("The extra QEMU arguments have a screen over SPICE of their own, which could be open to the network."),
                               i18n("Take it out, and use the setting for other viewers: plasma-vm set %1 spice on", config.name)));
    }
    if (!config.cards.isEmpty()) {
        if (CheckResult check = checkCards(); check.level != CheckLevel::Ok) {
            check.level = CheckLevel::Error;
            problems.append(check);
        }
        const QList<HostCards::Card> present = HostCards::read(HostUse::thisComputer());
        for (const CardConfig &card : config.cards) {
            if (const Status usable = HostCards::check(card, present, config.machine.iommu != Iommu::None); !usable) {
                problems.append(result(u"card"_s, i18n("Card %1", card.id), CheckLevel::Error, usable.error().message));
            }
        }
    }
    if (config.vsock.number != 0) {
        if (CheckResult check = checkVsock(); check.level != CheckLevel::Ok) {
            check.level = CheckLevel::Error;
            problems.append(check);
        }
        const auto same = std::ranges::find_if(others, [&vm, &config](const KnownVm &other) {
            return other.config && other.folder != vm.folder && other.config->vsock.number == config.vsock.number;
        });
        if (same != others.end()) {
            problems.append(result(u"vsock-number"_s,
                                   i18n("vsock"),
                                   CheckLevel::Error,
                                   i18n("%1 has the same number %2 for its vsock channel.", same->validConfig().name, config.vsock.number),
                                   i18n("Choose another one: plasma-vm set %1 vsock on", config.name)));
        }
    }
    if (const SmartcardConfig &card = config.smartcard; card.source == CardSource::Certificates && !QFileInfo::exists(card.folder + u"/cert9.db"_s)) {
        problems.append(result(u"smartcard"_s,
                               i18n("Smartcard reader"),
                               CheckLevel::Error,
                               i18n("The folder %1 has no database with certificates (cert9.db).", card.folder),
                               i18n("Make it with certutil, as the manual says, or choose another folder.")));
    }
    return problems;
}

} // namespace

QList<CheckResult> preflight(const KnownVm &vm, const QList<KnownVm> &others)
{
    QList<CheckResult> problems;
    const auto addIfNotOk = [&problems](const CheckResult &check) {
        if (check.level == CheckLevel::Error) {
            problems.append(check);
        }
    };

    if (!vm.config) {
        problems.append(
            result(u"config"_s, i18n("Configuration"), CheckLevel::Error, vm.error ? vm.error->fullText() : i18n("The configuration could not be read.")));
        return problems;
    }
    const VmConfig &config = *vm.config;
    if (vm.duplicateUuid || vm.duplicateName) {
        problems.append(result(u"duplicate"_s,
                               i18n("Identity"),
                               CheckLevel::Error,
                               i18n("Another known virtual machine has the same name or identity (a copied folder)."),
                               i18n("Give one of them a new identity: plasma-vm new-identity <folder> --name <new name>")));
        return problems;
    }

    if (config.isTemplate) {
        problems.append(result(u"template"_s,
                               i18n("Template"),
                               CheckLevel::Error,
                               i18n("%1 is a template, which cannot be started.", config.name),
                               i18n("Make a virtual machine from it, or turn it back into a virtual machine.")));
        return problems;
    }

    std::optional<QemuInfo> qemu;
    addIfNotOk(checkQemu(&qemu));
    addIfNotOk(checkRuntimeDir());
    addIfNotOk(checkSystemd());
    addIfNotOk(checkLauncher());
    if (config.machine.accel == Accel::Kvm) {
        addIfNotOk(checkKvm());
    }

    if (qemu && !qemu->hasMachine(config.machine.version)) {
        problems.append(result(u"machine-type"_s,
                               i18n("Machine type"),
                               CheckLevel::Error,
                               i18n("The installed QEMU no longer offers the machine type %1 this virtual machine was created with.", config.machine.version),
                               i18n("Choose a current machine version (this changes the guest's hardware): plasma-vm set %1 machine-version %2",
                                    config.name,
                                    qemu->newestMachine(config.machine.chipset))));
    }

    problems += accelerationProblems(config, qemu);
    if (qemu && config.video.model == VideoModel::Virtio && !qemu->devices.isEmpty() && !qemu->hasDevice(u"virtio-vga"_s)) {
        problems.append(result(u"video"_s,
                               i18n("Display adapter"),
                               CheckLevel::Error,
                               i18n("The installed QEMU lacks the display adapter of VirtIO, which this virtual machine has."),
                               i18n("Install it (in Arch Linux it is in the packages qemu-hw-display-virtio-vga and qemu-hw-display-virtio-gpu), or choose "
                                    "another display adapter in the settings.")));
    }
    if (qemu && !qemu->devices.isEmpty()) {
        QList<std::pair<QString, QString>> devices;
        if (config.video.model != VideoModel::Virtio) {
            devices.append({CommandLine::driverOf(config.video.model), Hardware::label(config.video.model)});
        }
        if (config.vsock.number != 0) {
            devices.append({u"vhost-vsock-pci"_s, i18n("vsock")});
        }
        if (!config.memoryBlock.name.isEmpty()) {
            devices.append({u"ivshmem-plain"_s, i18n("Shared memory")});
        }
        if (config.smartcard.source != CardSource::None) {
            devices.append({u"ccid-card-emulated"_s, i18n("Smartcard reader")});
        }
        for (const NicConfig &nic : config.nics) {
            devices.append({CommandLine::driverOf(nic.model), Hardware::label(nic.model)});
        }
        QStringList missing;
        if (config.spiceScreen && !qemu->hasSpice) {
            missing.append(i18n("SPICE"));
        }
        for (const auto &[driver, label] : std::as_const(devices)) {
            if (!driver.isEmpty() && !qemu->hasDevice(driver) && !missing.contains(label)) {
                missing.append(label);
            }
        }
        if (!missing.isEmpty()) {
            problems.append(result(u"devices"_s,
                                   i18n("Devices"),
                                   CheckLevel::Error,
                                   i18n("The installed QEMU was built without: %1.", missing.join(u", "_s)),
                                   i18n("Choose another device in the settings, or install QEMU with it. QXL is only there when QEMU was built with SPICE.")));
        }
    }
    if (qemu && !qemu->hypervFunctions.isEmpty()) {
        QStringList missing;
        for (const QString &name : config.cpu.hypervFunctions) {
            if (!qemu->hypervFunctions.contains(name)) {
                missing.append(name);
            }
        }
        if (!missing.isEmpty()) {
            problems.append(result(u"hyperv-functions"_s,
                                   i18n("Functions of Hyper-V"),
                                   CheckLevel::Error,
                                   i18n("The processor or the kernel of this computer, or its QEMU, does not have: %1.", missing.join(u", "_s)),
                                   i18n("Take them out in the settings, page Advanced.")));
        }
    }
    if (qemu && !qemu->cpuFunctions.isEmpty()) {
        for (const CpuFeature &feature : config.cpu.features) {
            if (!qemu->cpuFunctions.contains(feature.name)) {
                problems.append(result(u"processor-function"_s,
                                       i18n("Processor functions"),
                                       CheckLevel::Error,
                                       i18n("The installed QEMU does not know the processor function %1.", feature.name),
                                       i18n("Take it out in the settings, page Advanced.")));
            }
        }
    }
    if (const QList<int> online = Processor::online(HostUse::thisComputer().root);
        !config.hostShare.cpus.isEmpty() && !online.isEmpty() && std::ranges::none_of(config.hostShare.cpus, [&online](int number) {
            return online.contains(number);
        })) {
        problems.append(
            result(u"processors"_s,
                   i18n("Processors of this computer"),
                   CheckLevel::Error,
                   i18n("This computer has none of the processors that the virtual machine has to stay on (%1).", Processor::listText(config.hostShare.cpus)),
                   i18n("Choose others in the settings, page Advanced.")));
    }

    problems.append(linkProblems(vm, others));

    const bool needsPasst = std::ranges::any_of(config.nics, [](const NicConfig &nic) {
        return nic.backend == NicBackend::Passt;
    });
    if (needsPasst && Paths::passtBinary().isEmpty()) {
        problems.append(result(u"passt"_s,
                               i18n("passt (NAT networking)"),
                               CheckLevel::Error,
                               i18n("passt was not found, and this virtual machine has a NAT network card."),
                               i18n("Install passt.")));
    }

    if (config.uefi) {
        const QString title = i18n("UEFI firmware");
        if (const Result<UefiImage> image = UefiImages::forVm(config, UefiImages::available()); !image) {
            problems.append(
                result(u"uefi"_s, title, CheckLevel::Error, image.error().message, i18n("Install the UEFI firmware for virtual machines (OVMF, edk2).")));
        }
        const QFileInfo store(VmStore::resolvePath(vm.folder, config.uefi->variables));
        if (!store.isFile() || !store.isReadable() || !store.isWritable()) {
            problems.append(result(u"uefi-variables"_s,
                                   title,
                                   CheckLevel::Error,
                                   i18n("The file with the UEFI settings, %1, is missing or cannot be written.", store.filePath()),
                                   i18n("Restore it, or make a new one: plasma-vm uefi reset %1", config.name)));
        }
    }
    if (config.tpm.enabled && Paths::swtpmBinary().isEmpty()) {
        problems.append(result(u"swtpm"_s,
                               i18n("swtpm (TPM 2.0)"),
                               CheckLevel::Error,
                               i18n("swtpm was not found, and this virtual machine has a TPM."),
                               i18n("Install swtpm.")));
    }

    if (Hardware::needsSharedMemory(config) && Paths::virtiofsdBinary().isEmpty()) {
        problems.append(result(u"virtiofsd"_s,
                               i18n("virtiofsd (shared folders)"),
                               CheckLevel::Error,
                               i18n("virtiofsd was not found, and this virtual machine has a shared folder."),
                               i18n("Install virtiofsd, or share the folder with 9p.")));
    }
    for (const SharedFolderConfig &folder : config.sharedFolders) {
        const QFileInfo info(folder.path);
        if (!info.isDir() || !info.isReadable() || !info.isExecutable()) {
            problems.append(result(u"share"_s,
                                   i18n("Shared folder %1", folder.name),
                                   CheckLevel::Error,
                                   i18n("The folder %1 does not exist or cannot be read.", folder.path),
                                   i18n("Make the folder available, or remove it: plasma-vm share remove %1 %2", config.name, folder.name)));
        }
    }

    for (const DiskConfig &disk : config.disks) {
        const QString path = VmStore::resolvePath(vm.folder, disk.file);
        if (disk.physical) {
            // Two VMs may have it in their settings. Only one of them at a time gets it from the kernel.
            if (const auto usable = PhysicalDisks::check(disk, PhysicalDisks::read(HostUse::thisComputer())); !usable) {
                problems.append(result(u"physical-disk"_s, i18n("Disk %1", disk.id), CheckLevel::Error, usable.error().message));
            }
            continue;
        }
        const QFileInfo info(path);
        if (!info.isFile()) {
            problems.append(result(u"disk"_s, i18n("Disk %1", disk.id), CheckLevel::Error, i18n("The image file %1 does not exist.", path)));
            continue;
        }
        if (!info.isReadable() || (!disk.readOnly && !info.isWritable())) {
            problems.append(result(u"disk"_s,
                                   i18n("Disk %1", disk.id),
                                   CheckLevel::Error,
                                   i18n("The image file %1 cannot be opened with the access this disk needs.", path)));
            continue;
        }
        if (const QString missing = SharedImages::missingPart(path, QemuImg::formatOf(disk)); !missing.isEmpty()) {
            problems.append(
                result(u"disk"_s,
                       i18n("Disk %1", disk.id),
                       CheckLevel::Error,
                       i18n("The image file %1 has only the differences to %2, which does not exist.", path, missing),
                       i18n("For a linked clone, that is a disk of the original. Connect its drive, or put the folder of the original back in its place.")));
            continue;
        }
        if (!disk.readOnly && QFileInfo::exists(SharedImages::listFile(vm.folder))) {
            // Only possible when somebody changed the settings by hand.
            if (const QStringList clones = SharedImages::users(vm.folder, {info.canonicalFilePath()}, others); !clones.isEmpty()) {
                problems.append(
                    result(u"disk-shared"_s,
                           i18n("Disk %1", disk.id),
                           CheckLevel::Error,
                           i18n("The image file %1 is what these linked clones build on: %2. Writing to it destroys them.", path, clones.join(u", "_s)),
                           i18n("Give the disk its own image again, or make it read-only.")));
                continue;
            }
        }
        for (const KnownVm &other : others) {
            if (!other.config || other.folder == vm.folder) {
                continue;
            }
            for (const DiskConfig &otherDisk : other.config->disks) {
                const bool sameFile = QFileInfo(VmStore::resolvePath(other.folder, otherDisk.file)).canonicalFilePath() == info.canonicalFilePath();
                if (sameFile && !(disk.readOnly && otherDisk.readOnly)) {
                    problems.append(result(u"disk-shared"_s,
                                           i18n("Disk %1", disk.id),
                                           CheckLevel::Error,
                                           i18n("The image file %1 is also a disk of the virtual machine %2. Two machines writing one image destroys it.",
                                                path,
                                                other.validConfig().name),
                                           i18n("Remove the disk from one of them, or make it read-only in both.")));
                }
            }
        }
    }

    for (const CdromConfig &cdrom : config.cdroms) {
        const QString path = VmStore::resolvePath(vm.folder, cdrom.file);
        if (cdrom.file.isEmpty()) {
            continue;
        }
        if (const QFileInfo info(path); !info.isFile() || !info.isReadable()) {
            problems.append(result(u"cdrom"_s,
                                   i18n("CD drive %1", cdrom.id),
                                   CheckLevel::Error,
                                   i18n("The ISO file %1 does not exist or cannot be read.", path),
                                   i18n("Put another CD in the drive, or empty it: plasma-vm cd eject %1 %2", config.name, cdrom.id)));
        }
    }

    for (const FloppyConfig &floppy : config.floppies) {
        if (floppy.file.isEmpty()) {
            continue;
        }
        const QFileInfo info(VmStore::resolvePath(vm.folder, floppy.file));
        if (!info.isFile() || !info.isReadable() || (!floppy.readOnly && !info.isWritable())) {
            problems.append(result(u"floppy"_s,
                                   i18n("Floppy drive %1", floppy.id),
                                   CheckLevel::Error,
                                   i18n("The image file %1 does not exist, or cannot be opened with the access this drive needs.", info.filePath()),
                                   i18n("Insert another image, or empty the drive: plasma-vm floppy eject %1 %2", config.name, floppy.id)));
        }
    }

    for (const NicConfig &nic : config.nics) {
        if (nic.backend == NicBackend::Bridge) {
            addIfNotOk(checkBridge(nic));
        } else if (nic.backend == NicBackend::Internal) {
            addIfNotOk(checkInternalNetwork(nic, vm, others));
        }
    }
    for (const SerialConfig &serial : config.serials) {
        if (serial.backend == SerialBackend::Host) {
            addIfNotOk(checkSerialPort(serial, vm, others));
        }
    }

    if (const Result<QString> runtimeDir = Paths::runtimeDir(config.uuid)) {
        const QStringList sockets = CommandLine::socketPaths(config, GenContext{vm.folder, *runtimeDir});
        for (const QString &socket : sockets) {
            if (QFile::encodeName(socket).size() > Paths::MaxSocketPathLength) {
                problems.append(result(u"socket-path"_s,
                                       i18n("Runtime directory"),
                                       CheckLevel::Error,
                                       i18n("The socket path %1 is longer than the system allows (%2 bytes).", socket, Paths::MaxSocketPathLength)));
                break;
            }
        }
    }
    return problems;
}

QStringList warnings(const VmConfig &config, const std::optional<QemuInfo> &qemu)
{
    QStringList texts;
    if (qemu && qemu->isMachineDeprecated(config.machine.version)) {
        texts.append(i18n("The machine type %1 is deprecated in the installed QEMU and will be removed in a later QEMU version.", config.machine.version));
    }
    if (config.lifecycle.shutdownTimeoutSec > SafeShutdownTimeoutSec) {
        texts.append(i18n("The shutdown timeout of %1 seconds can be cut short when the computer itself shuts down, which allows about two minutes.",
                          config.lifecycle.shutdownTimeoutSec));
    }
    if (const QString silent = soundWarning(config); !silent.isEmpty()) {
        texts.append(silent);
    }
    const QString root = HostUse::thisComputer().root;
    if (config.machine.accel == Accel::Kvm) {
        if (const QStringList missing = Processor::missingFunctions(config.cpu, root); !missing.isEmpty()) {
            texts.append(i18n("This computer does not have these processor functions, and the guest runs without them: %1", missing.join(u", "_s)));
        }
    }
    if (const QList<int> online = Processor::online(root); !online.isEmpty()) {
        QList<int> gone = config.hostShare.cpus;
        gone.removeIf([&online](int number) {
            return online.contains(number);
        });
        if (!gone.isEmpty()) {
            texts.append(i18n("This computer does not have all processors that the virtual machine has to stay on. Not there: %1", Processor::listText(gone)));
        }
    }
    if (!config.extraArgs.isEmpty()) {
        texts.append(i18n("This virtual machine uses custom QEMU arguments."));
    }
    return texts;
}

} // namespace PlasmaVm::HostCheck
