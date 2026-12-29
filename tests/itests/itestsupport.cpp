// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "itestsupport.h"

#include "config/vmstore.h"
#include "qmp/qmpclient.h"
#include "registry/localaccess.h"
#include "util/fileio.h"
#include "util/process.h"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QProcess>
#include <QStandardPaths>
#include <QThread>
#include <QtEndian>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm::ITest
{

namespace
{

/// Own to this process: the cleanup of one suite must not end the guests of another one that
/// runs at the same time.
QString unitPrefix()
{
    return u"plasma-vm-itest%1-"_s.arg(QCoreApplication::applicationPid());
}

/// Gives the streams of the guests their ports. A session manager does that otherwise, and the
/// tests run without one.
const QByteArray PipeWireProperties = "adapter.auto-port-config = { mode = dsp }";

/// Root password of the throwaway guests.
constexpr QLatin1StringView GuestPassword("test");

QString readFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

} // namespace

QJsonObject Outcome::json() const
{
    return QJsonDocument::fromJson(out.toUtf8()).object();
}

Environment &Environment::instance()
{
    static Environment environment;
    return environment;
}

Environment::Environment()
    : m_testDir(qEnvironmentVariable("PVM_TEST_DIR"))
    , m_accel(qEnvironmentVariable("PVM_TEST_ACCEL", u"kvm"_s))
{
    if (m_testDir.isEmpty()) {
        return;
    }
    const QString imageName = qEnvironmentVariable("PVM_TEST_IMAGE");
    if (!imageName.isEmpty()) {
        m_image = QDir(m_testDir).filePath(u"images/"_s + imageName);
    }
    m_work = QDir(m_testDir).filePath(u"work/"_s + QString::number(QCoreApplication::applicationPid()));
    QDir(m_work).removeRecursively();
    QDir().mkpath(m_work + u"/home"_s);

    // QEMU is started through a small script. The unit is started by the systemd user manager,
    // so neither the affinity nor the environment of this test process would carry over.
    // Guests get the lowest priority, are pinned when asked, and can only reach a PipeWire of the test itself: no test
    // makes a sound (TST-16).
    const QByteArray cpus = qEnvironmentVariable("PVM_TEST_CPUS").toUtf8();
    m_pipewireDir = qEnvironmentVariable("XDG_RUNTIME_DIR") + u"/plasma-vm-itest-"_s + QString::number(QCoreApplication::applicationPid());
    m_qemuOverride = m_work + u"/qemu-for-tests"_s;
    QFile wrapper(m_qemuOverride);
    if (wrapper.open(QIODevice::WriteOnly)) {
        wrapper.write("#!/bin/sh\nexport PIPEWIRE_RUNTIME_DIR='" + m_pipewireDir.toUtf8() + "'\nunset PIPEWIRE_REMOTE\n"
                      // Together with the ones that the launcher gives, which end with a brace.
                      "PIPEWIRE_PROPS=\"${PIPEWIRE_PROPS:-{ \\}}\"\nexport PIPEWIRE_PROPS=\"${PIPEWIRE_PROPS%?} " + PipeWireProperties + " }\"\n"
                      // A virtual machine that has processors of its own keeps those.
                      + (cpus.isEmpty() ? QByteArray() : "[ \"$(nproc)\" = \"$(nproc --all)\" ] && taskset -cp '" + cpus + "' $$ > /dev/null\n")
                      + "exec nice -n 19 qemu-system-x86_64 \"$@\"\n");
        wrapper.close();
        wrapper.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    }
}

QString Environment::unavailableReason() const
{
    if (m_testDir.isEmpty()) {
        return u"PVM_TEST_DIR is not set; run these tests through \"make itests\""_s;
    }
    if (!QFileInfo(m_testDir).isDir()) {
        return u"the test folder %1 does not exist (is the test disk mounted?)"_s.arg(m_testDir);
    }
    if (m_image.isEmpty() || !QFileInfo(m_image).isFile()) {
        return u"the guest image is missing; see tests/itests/README.md"_s;
    }
    if (QStandardPaths::findExecutable(u"qemu-system-x86_64"_s).isEmpty() || QStandardPaths::findExecutable(u"qemu-img"_s).isEmpty()) {
        return u"QEMU is not installed"_s;
    }
    if (m_accel != u"kvm"_s && m_accel != u"tcg"_s) {
        return u"PVM_TEST_ACCEL must be kvm or tcg"_s;
    }
    return {};
}

QString Environment::accel() const
{
    return m_accel;
}

QString Environment::location() const
{
    return m_work + u"/home/VM"_s;
}

QString Environment::folderOf(const QString &name) const
{
    return QDir(location()).filePath(name);
}

QString Environment::serialLog(const QString &name) const
{
    return folderOf(name) + u"/logs/serial0.log"_s;
}

int Environment::bootTimeoutMs() const
{
    // Full emulation is many times slower than hardware virtualization.
    return m_accel == u"tcg"_s ? 900000 : 180000;
}

QString Environment::pipewireDir() const
{
    return m_pipewireDir;
}

QString Environment::workDir() const
{
    return m_work;
}

QString Environment::overlayOf(const QString &name) const
{
    return m_overlays.value(name);
}

QProcessEnvironment Environment::toolEnvironment() const
{
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(u"HOME"_s, m_work + u"/home"_s);
    environment.insert(u"XDG_CONFIG_HOME"_s, m_work + u"/home/.config"_s);
    environment.insert(u"XDG_CACHE_HOME"_s, m_work + u"/home/.cache"_s);
    environment.insert(u"XDG_STATE_HOME"_s, m_work + u"/home/.state"_s);
    environment.insert(u"PLASMA_VM_UNIT_PREFIX"_s, unitPrefix());
    environment.insert(u"PLASMA_VM_LAUNCHER"_s, QStringLiteral(PVM_LAUNCHER_BINARY));
    environment.insert(u"PLASMA_VM_CLI"_s, QStringLiteral(PVM_CLI_BINARY));
    environment.insert(u"PLASMA_VM_SWITCH"_s, QStringLiteral(PVM_SWITCH_BINARY));
    // Never the wallet of the desktop (TST-40).
    environment.insert(u"PLASMA_VM_WALLET_BUS"_s, u"unix:path=/nonexistent"_s);
    // Nor the login manager of this computer (TST-48).
    environment.insert(u"PLASMA_VM_LOGIND_BUS"_s, u"unix:path=/nonexistent"_s);
    environment.insert(u"LC_ALL"_s, u"C.UTF-8"_s);
    environment.insert(u"PLASMA_VM_QEMU"_s, m_qemuOverride);
    environment.insert(u"PIPEWIRE_RUNTIME_DIR"_s, m_pipewireDir);
    environment.remove(u"PIPEWIRE_REMOTE"_s);
    return environment;
}

Outcome Environment::tool(const QStringList &arguments, int timeoutMs, const QHash<QString, QString> &extraEnvironment, const QByteArray &input) const
{
    QProcess process;
    QProcessEnvironment environment = toolEnvironment();
    for (auto it = extraEnvironment.constBegin(); it != extraEnvironment.constEnd(); ++it) {
        environment.insert(it.key(), it.value());
    }
    process.setProcessEnvironment(environment);
    if (input.isEmpty()) {
        process.setStandardInputFile(QProcess::nullDevice());
    }
    process.start(QStringLiteral(PVM_CLI_BINARY), arguments);
    Outcome outcome;
    if (!process.waitForStarted(10000)) {
        outcome.err = u"cannot start plasma-vm"_s;
        return outcome;
    }
    if (!input.isEmpty()) {
        process.write(input);
        process.closeWriteChannel();
    }
    if (!process.waitForFinished(timeoutMs)) {
        process.kill();
        process.waitForFinished(5000);
        outcome.err = u"plasma-vm did not finish in time"_s;
        return outcome;
    }
    outcome.exitCode = process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -2;
    outcome.out = QString::fromUtf8(process.readAllStandardOutput());
    outcome.err = QString::fromUtf8(process.readAllStandardError());
    return outcome;
}

QString Environment::imagesDir() const
{
    return QDir(m_testDir).filePath(u"images"_s);
}

bool Environment::useImage(const QString &fileName)
{
    const QString path = QDir(m_testDir).filePath(u"images/"_s + fileName);
    if (!QFileInfo(path).isFile()) {
        return false;
    }
    m_image = path;
    return true;
}

Status Environment::agree(const QString &folder, const VmConfig &config) const
{
    const QByteArray before = qgetenv("XDG_CONFIG_HOME");
    const bool wasSet = qEnvironmentVariableIsSet("XDG_CONFIG_HOME");
    qputenv("XDG_CONFIG_HOME", toolEnvironment().value(u"XDG_CONFIG_HOME"_s).toUtf8());
    const Status agreed = LocalAccess::agree(folder, config);
    if (wasSet) {
        qputenv("XDG_CONFIG_HOME", before);
    } else {
        qunsetenv("XDG_CONFIG_HOME");
    }
    return agreed;
}

void Environment::forgetAgreements() const
{
    QFile::remove(toolEnvironment().value(u"XDG_CONFIG_HOME"_s) + u"/plasma-virtual-machines/access.json"_s);
}

Status Environment::createVm(const QString &name, const QStringList &extraArguments, const QString &overlayDir)
{
    const QString directory = overlayDir.isEmpty() ? m_work : overlayDir;
    QDir().mkpath(directory);
    const QString overlay = directory + u'/' + name + u"-overlay.qcow2"_s;
    QFile::remove(overlay);
    m_overlays.insert(name, overlay);
    const Result<ProcessOutput> made =
        runProcess(u"qemu-img"_s, {u"create"_s, u"-q"_s, u"-f"_s, u"qcow2"_s, u"-b"_s, m_image, u"-F"_s, u"qcow2"_s, overlay}, 60000);
    if (!made || made->exitCode != 0) {
        return fail(ErrorCode::Failure, u"cannot create the overlay image"_s, {made ? QString::fromLocal8Bit(made->standardError) : made.error().message});
    }
    QStringList arguments{u"create"_s, name, u"--image"_s, overlay, u"--memory"_s, u"1G"_s, u"--cpus"_s, u"2"_s, u"--accel"_s, m_accel};
    arguments += extraArguments;
    const Outcome created = tool(arguments);
    if (created.exitCode != 0) {
        return fail(ErrorCode::Failure, u"plasma-vm create failed"_s, {created.err});
    }
    m_created.append(name);

    // The image runs systemd-firstboot, which waits for answers at the console. These
    // credentials answer it; the password only exists in this throwaway guest.
    const qsizetype elsewhere = extraArguments.indexOf(u"--location"_s);
    const QString folder = elsewhere < 0 ? folderOf(name) : QDir(extraArguments.value(elsewhere + 1)).filePath(name);
    Result<VmConfig> config = VmStore::load(folder);
    if (!config) {
        return fail(config.error());
    }
    const QStringList credentials{u"firstboot.locale=C.UTF-8"_s,
                                  u"firstboot.keymap=us"_s,
                                  u"firstboot.timezone=UTC"_s,
                                  u"passwd.plaintext-password.root="_s + QString(GuestPassword)};
    for (const QString &credential : credentials) {
        config->extraArgs << u"-smbios"_s << u"type=11,value=io.systemd.credential:"_s + credential;
    }
    if (const Status saved = VmStore::save(folder, *config); !saved) {
        return saved;
    }
    return agree(folder, *config);
}

QJsonObject Environment::status(const QString &name) const
{
    return tool({u"status"_s, name, u"--json"_s}).json();
}

QString Environment::state(const QString &name) const
{
    return status(name).value("state"_L1).toString();
}

QString Environment::uuid(const QString &name) const
{
    return status(name).value("uuid"_L1).toString();
}

QString Environment::runtimeDir(const QString &name) const
{
    return qEnvironmentVariable("XDG_RUNTIME_DIR") + u"/plasma-virtual-machines/"_s + uuid(name);
}

QString Environment::unitName(const QString &name) const
{
    return unitPrefix() + uuid(name) + u".service"_s;
}

bool Environment::waitForLog(const QString &name, const QRegularExpression &expression, int timeoutMs) const
{
    const QDeadlineTimer deadline(timeoutMs);
    while (!deadline.hasExpired()) {
        if (expression.match(readFile(serialLog(name))).hasMatch()) {
            return true;
        }
        QThread::msleep(500);
    }
    return false;
}

bool Environment::waitForState(const QString &name, const QString &wanted, int timeoutMs) const
{
    const QDeadlineTimer deadline(timeoutMs);
    while (!deadline.hasExpired()) {
        if (state(name) == wanted) {
            return true;
        }
        QThread::msleep(500);
    }
    return false;
}

void Environment::keepScreenshot(const QString &name) const
{
    const QString path = QDir::temp().filePath(u"itest-"_s + name + u".png"_s);
    Result<QmpClient> client = QmpClient::connectTo(runtimeDir(name) + u"/qmp-ctl.sock"_s, 5000);
    if (client) {
        (void)client->execute(u"screendump"_s, {{u"filename"_s, path}, {u"format"_s, u"png"_s}});
        qInfo("the screen of the guest is in %s", qPrintable(path));
    }
}

void Environment::adopt(const QString &name)
{
    m_created.append(name);
}

void Environment::stopAll() const
{
    for (const QString &name : m_created) {
        if (state(name) != u"stopped"_s) {
            (void)tool({u"stop"_s, name, u"--force"_s}, 60000);
        }
    }
}

void Environment::destroyAll()
{
    for (const QString &name : std::as_const(m_created)) {
        (void)tool({u"stop"_s, name, u"--force"_s}, 60000);
        (void)tool({u"delete"_s, name, u"--yes"_s}, 60000);
    }
    m_created.clear();
    QDir(m_pipewireDir).removeRecursively();
    // Whatever a failed test left behind: units of this test process, and nothing else.
    (void)runProcess(u"systemctl"_s, {u"--user"_s, u"kill"_s, u"--signal=KILL"_s, unitPrefix() + u"*.service"_s}, 30000);
    (void)runProcess(u"systemctl"_s, {u"--user"_s, u"stop"_s, unitPrefix() + u"*.service"_s}, 60000);
    QDir(m_work).removeRecursively();
    QDir().mkpath(m_work + u"/home"_s);
}

SerialSession::SerialSession(UnixSocket socket)
    : m_socket(std::move(socket))
{
}

Result<SerialSession> SerialSession::open(const QString &vmName, int timeoutMs)
{
    return openSocket(Environment::instance().runtimeDir(vmName) + u"/serial0.sock"_s, timeoutMs);
}

Result<SerialSession> SerialSession::openSocket(const QString &path, int timeoutMs)
{
    Result<UnixSocket> socket = UnixSocket::connectTo(path, 5000);
    if (!socket) {
        return fail(socket.error());
    }
    SerialSession session(std::move(*socket));

    // Wake the console and log in. A login prompt may already be waiting, or appear
    // only after a key press.
    static const QRegularExpression loginPrompt(u"login: $"_s);
    static const QRegularExpression shellPrompt(u"[#$] $"_s);
    if (const Status sent = session.send(u"\n"_s); !sent) {
        return fail(sent.error());
    }
    const Result<QString> prompt = session.readUntil(QRegularExpression(u"(login: |[#$] )$"_s), timeoutMs);
    if (!prompt) {
        return fail(prompt.error());
    }
    if (loginPrompt.match(*prompt).hasMatch()) {
        if (const Status sent = session.send(u"root\n"_s); !sent) {
            return fail(sent.error());
        }
        if (const Result<QString> asked = session.readUntil(QRegularExpression(u"Password: $"_s), timeoutMs); !asked) {
            return fail(asked.error());
        }
        if (const Status sent = session.send(QString(GuestPassword) + u'\n'); !sent) {
            return fail(sent.error());
        }
        if (const Result<QString> shell = session.readUntil(shellPrompt, timeoutMs); !shell) {
            return fail(shell.error());
        }
    }
    // Bash wraps its prompt in bracketed-paste control codes on a terminal.
    if (const Result<int> setup = session.run(u"bind 'set enable-bracketed-paste off' 2>/dev/null; true"_s, nullptr, timeoutMs); !setup) {
        return fail(setup.error());
    }
    return session;
}

Status SerialSession::send(const QString &text)
{
    return m_socket.send(text.toUtf8(), {}, 10000);
}

void SerialSession::close()
{
    // Lets QEMU take over what was sent last.
    QThread::msleep(300);
    m_socket.close();
}

Result<QString> SerialSession::readUntil(const QRegularExpression &expression, int timeoutMs)
{
    const QDeadlineTimer deadline(timeoutMs);
    for (;;) {
        const QString text = QString::fromUtf8(m_buffer);
        if (expression.match(text).hasMatch()) {
            m_buffer.clear();
            return text;
        }
        if (deadline.hasExpired()) {
            return fail(ErrorCode::Timeout, u"the guest did not print the expected text in time"_s, {text.right(400)});
        }
        const Result<ReadResult> received = m_socket.receive(static_cast<int>(std::min<qint64>(deadline.remainingTime(), 1000)));
        if (!received) {
            return fail(received.error());
        }
        if (received->state == ReadState::Closed) {
            return fail(ErrorCode::Io, u"the serial port was closed"_s, {text.right(400)});
        }
        m_buffer.append(received->data);
    }
}

Result<int> SerialSession::run(const QString &command, QString *output, int timeoutMs)
{
    // The typed command is echoed back with the unexpanded "$?", so only the printed
    // result line can match the pattern with digits.
    if (const Status sent = send(command + u"; echo __RC=$?__\n"_s); !sent) {
        return fail(sent.error());
    }
    static const QRegularExpression result(u"__RC=([0-9]+)__"_s);
    const Result<QString> text = readUntil(result, timeoutMs);
    if (!text) {
        return fail(text.error());
    }
    if (output != nullptr) {
        *output = *text;
    }
    return result.match(*text).captured(1).toInt();
}

namespace
{

constexpr qsizetype SectorSize = 2048;

/// ISO 9660 stores numbers in both byte orders, one after the other.
QByteArray bothOrders32(quint32 value)
{
    QByteArray bytes(8, '\0');
    qToLittleEndian(value, bytes.data());
    qToBigEndian(value, bytes.data() + 4);
    return bytes;
}

QByteArray bothOrders16(quint16 value)
{
    QByteArray bytes(4, '\0');
    qToLittleEndian(value, bytes.data());
    qToBigEndian(value, bytes.data() + 2);
    return bytes;
}

} // namespace

namespace
{

/// Writes a CD image with an empty folder and @p bootImage, which the BIOS starts the way
/// @p bootEntry (the first eight bytes of the El Torito entry) says.
Status writeIso(const QString &path, const QString &label, const QByteArray &bootEntry, const QByteArray &bootImage)
{
    // Sectors: 16 volume descriptor, 17 boot record, 18 end marker, 19 boot catalogue,
    // 20 root directory, 21 boot image.
    const auto sectors = static_cast<quint32>(21 + (bootImage.size() + SectorSize - 1) / SectorSize);
    const QByteArray rootRecord = QByteArray::fromHex("2200") + bothOrders32(20) + bothOrders32(SectorSize) + QByteArray::fromHex("7e0c1700000000020000")
        + bothOrders16(1) + QByteArray::fromHex("0100");
    QByteArray volume(SectorSize, '\0');
    volume.replace(0,
                   7,
                   QByteArray("\x01"
                              "CD001\x01",
                              7));
    volume.replace(8, 32, QByteArray(32, ' '));
    volume.replace(40, 32, label.toLatin1().leftJustified(32, ' ', true));
    volume.replace(80, 8, bothOrders32(sectors));
    volume.replace(120, 4, bothOrders16(1));
    volume.replace(124, 4, bothOrders16(1));
    volume.replace(128, 4, bothOrders16(SectorSize));
    volume.replace(156, 34, rootRecord);
    volume[881] = 1;
    QByteArray bootRecord(SectorSize, '\0');
    bootRecord.replace(0,
                       7,
                       QByteArray("\x00"
                                  "CD001\x01",
                                  7));
    bootRecord.replace(7, 23, "EL TORITO SPECIFICATION");
    bootRecord[0x47] = 19;
    QByteArray end(SectorSize, '\0');
    end.replace(0,
                7,
                QByteArray("\xff"
                           "CD001\x01",
                           7));
    // The validation entry (its words add up to zero) and one bootable entry.
    const QByteArray catalogue = QByteArray::fromHex("01").leftJustified(28, '\0') + QByteArray::fromHex("aa5555aa")
        + QByteArray(bootEntry + QByteArray::fromHex("15000000")).leftJustified(32, '\0');
    const QByteArray parentRecord = rootRecord.first(33) + '\x01';

    QByteArray image(16 * SectorSize, '\0');
    image += volume + bootRecord + end + catalogue.leftJustified(SectorSize, '\0') + QByteArray(rootRecord + parentRecord).leftJustified(SectorSize, '\0')
        + bootImage.leftJustified(qsizetype(sectors - 21) * SectorSize, '\0');
    return writeFileAtomic(path, image);
}

} // namespace

Status writeFloppyIso(const QString &path, const QString &label, const QByteArray &floppy)
{
    // Shown to the system on it as a 1.44 MB floppy; one sector is loaded.
    return writeIso(path, label, QByteArray::fromHex("8802000000000100"), floppy);
}

Status writeBootableIso(const QString &path, const QString &label, const QByteArray &message)
{
    // The boot sector. BIOS loads it at 0x7c00 in 16-bit mode:
    //   cli; xor ax,ax; mov ds,ax; mov si,0x7c20
    //   next: lodsb; or al,al; jz done; mov dx,0x3f8; out dx,al; jmp next
    //   done: hlt; jmp done
    QByteArray boot = QByteArray::fromHex("fa31c08ed8be207cac08c07406baf803eeebf5f4ebfd").leftJustified(0x20, '\x90');
    boot += message + '\0';
    if (boot.size() > 510) {
        return fail(ErrorCode::Usage, u"the message is too long"_s);
    }
    boot = boot.leftJustified(510, '\0') + QByteArray::fromHex("55aa");
    // No emulation; four sectors of 512 bytes are loaded.
    return writeIso(path, label, QByteArray::fromHex("8800000000000400"), boot);
}

} // namespace PlasmaVm::ITest
