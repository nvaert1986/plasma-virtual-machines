// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "util/result.h"
#include "util/unixsocket.h"

#include <QHash>
#include <QJsonObject>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QString>
#include <QStringList>

namespace PlasmaVm::ITest
{

/// Result of one run of the `plasma-vm` program.
struct Outcome {
    int exitCode = -1;
    QString out;
    QString err;

    [[nodiscard]] QJsonObject json() const;
};

/// The isolated world the guest boot tests run in.
///
/// Everything is kept apart from the user's own virtual machines: a private home with
/// its own registry and VM location under the test folder, and a unit name prefix of
/// its own. Settings come from the environment:
///
///   PVM_TEST_DIR    folder on the test disk (required); images are in its `images/`
///   PVM_TEST_IMAGE  file name of the guest image inside `images/`
///   PVM_TEST_ACCEL  `kvm` (default) or `tcg`
///   PVM_TEST_CPUS   CPU list to pin the guests to, such as `8-11` (optional)
class Environment
{
public:
    static Environment &instance();

    /// Empty when the tests can run; otherwise the reason they cannot.
    [[nodiscard]] QString unavailableReason() const;

    [[nodiscard]] QString accel() const;
    [[nodiscard]] QString location() const;
    [[nodiscard]] QString folderOf(const QString &name) const;
    [[nodiscard]] QString serialLog(const QString &name) const;

    /// Runs `plasma-vm` with the test environment, plus @p extraEnvironment. It reads @p input
    /// as its standard input.
    [[nodiscard]] Outcome
    tool(const QStringList &arguments, int timeoutMs = 240000, const QHash<QString, QString> &extraEnvironment = {}, const QByteArray &input = {}) const;

    /// The environment tool() uses, for tests that start the program themselves.
    [[nodiscard]] QProcessEnvironment toolEnvironment() const;

    /// The only place where the guests look for PipeWire. Empty unless a test starts one there.
    [[nodiscard]] QString pipewireDir() const;

    /// Where the images of the guests are.
    [[nodiscard]] QString imagesDir() const;

    /// Folder for this run's files on the test disk.
    [[nodiscard]] QString workDir() const;

    /// Uses another image inside `images/` for the VMs that are made from now on. False when it is missing.
    [[nodiscard]] bool useImage(const QString &fileName);

    /// Agrees to what the settings of a VM name, as the user does for a VM that was changed by hand (CFG-36).
    [[nodiscard]] Status agree(const QString &folder, const VmConfig &config) const;
    /// Forgets all that was agreed to, as on a computer to which the VMs were copied.
    void forgetAgreements() const;

    /// Creates a VM whose disk is a throwaway overlay of the guest image, so the image
    /// itself is never written to.
    /// @p overlayDir places the overlay somewhere else than the run's work folder.
    [[nodiscard]] Status createVm(const QString &name, const QStringList &extraArguments = {}, const QString &overlayDir = {});

    /// Takes over the care for a VM that the tested program made itself.
    void adopt(const QString &name);

    /// Saves a picture of the guest's screen in the temporary folder, to look into a failure.
    void keepScreenshot(const QString &name) const;

    /// Path of the overlay image createVm() made for a VM.
    [[nodiscard]] QString overlayOf(const QString &name) const;

    /// State as `status --json` reports it.
    [[nodiscard]] QString state(const QString &name) const;
    [[nodiscard]] QJsonObject status(const QString &name) const;
    [[nodiscard]] QString uuid(const QString &name) const;
    [[nodiscard]] QString runtimeDir(const QString &name) const;
    [[nodiscard]] QString unitName(const QString &name) const;

    /// Waits until the serial log of a VM matches. Returns false on timeout.
    [[nodiscard]] bool waitForLog(const QString &name, const QRegularExpression &expression, int timeoutMs) const;

    /// Waits until the VM reaches a state. Returns false on timeout.
    [[nodiscard]] bool waitForState(const QString &name, const QString &state, int timeoutMs) const;

    /// Time allowed for a guest to boot to its login prompt.
    [[nodiscard]] int bootTimeoutMs() const;

    /// Powers off every VM made by createVm(), so guests do not pile up between tests.
    void stopAll() const;

    /// Stops and deletes every VM of this test run, and removes leftovers. Safe to call
    /// at any time, also after a failed test.
    void destroyAll();

private:
    Environment();

    QString m_testDir;
    QString m_image;
    QString m_work;
    QString m_accel;
    QString m_qemuOverride;
    QString m_pipewireDir;
    QStringList m_created;
    QHash<QString, QString> m_overlays;
};

/// Writes a tiny bootable CD image that prints @p message on the first serial port. The
/// volume label is @p label (upper case letters and digits).
[[nodiscard]] Status writeBootableIso(const QString &path, const QString &label, const QByteArray &message);

/// Writes a CD image that starts the system on @p floppy, a 1.44 MB floppy image.
[[nodiscard]] Status writeFloppyIso(const QString &path, const QString &label, const QByteArray &floppy);

/// A logged-in shell on a guest's serial console.
class SerialSession
{
public:
    /// Connects to the first serial port of a running VM and logs in as root.
    [[nodiscard]] static Result<SerialSession> open(const QString &vmName, int timeoutMs = 120000);

    /// The same for the socket of a serial port.
    [[nodiscard]] static Result<SerialSession> openSocket(const QString &path, int timeoutMs = 120000);

    /// Runs a shell command in the guest. Returns its exit status; the output is in
    /// @p output when given.
    [[nodiscard]] Result<int> run(const QString &command, QString *output = nullptr, int timeoutMs = 60000);

    /// Sends text without waiting for anything.
    [[nodiscard]] Status send(const QString &text);

    /// Disconnects. Needed before anything that makes the guest print a lot, such as a
    /// shutdown: QEMU sends serial output byte by byte, so a client that stays connected
    /// without reading blocks the guest's console after a few hundred bytes.
    void close();

private:
    explicit SerialSession(UnixSocket socket);

    [[nodiscard]] Result<QString> readUntil(const QRegularExpression &expression, int timeoutMs);

    UnixSocket m_socket;
    QByteArray m_buffer;
};

} // namespace PlasmaVm::ITest

/// Skips the whole test class when the guest boot tests cannot run here.
#define ITEST_REQUIRE_ENVIRONMENT()                                                                                                                            \
    do {                                                                                                                                                       \
        const QString reason = PlasmaVm::ITest::Environment::instance().unavailableReason();                                                                   \
        if (!reason.isEmpty()) {                                                                                                                               \
            QSKIP(qPrintable(reason));                                                                                                                         \
        }                                                                                                                                                      \
    } while (false)
