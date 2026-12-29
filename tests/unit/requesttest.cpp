// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// What the file manager asks of the application (WIN-26 to WIN-30, DOL-2 to DOL-9).

#include "config/vmstore.h"
#include "lifecycle/vmmonitor.h"
#include "mainwindow.h"
#include "newvmwizard.h"
#include "openrequest.h"
#include "settingsdialog.h"
#include "testsupport.h"
#include "util/paths.h"
#include "util/process.h"

#include <KLocalizedString>
#include <KUrlRequester>

#include <QApplication>
#include <QDialogButtonBox>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QRadioButton>
#include <QTemporaryDir>
#include <QTest>
#include <QTreeWidget>

#include <unistd.h>

using namespace PlasmaVm;
using namespace Qt::StringLiterals;
using Action = OpenRequest::Action;

Q_DECLARE_METATYPE(PlasmaVm::OpenRequest::Action)

namespace
{

const QString Uuid = u"11111111-2222-4333-8444-555555555555"_s;

/// The window in front that the user has to answer.
QWidget *question()
{
    QWidget *found = nullptr;
    (void)QTest::qWaitFor(
        [&found] {
            found = QApplication::activeModalWidget();
            return found != nullptr && found->isVisible();
        },
        10000);
    return found;
}

QString textOf(const QWidget *widget)
{
    QStringList texts;
    const QList<QLabel *> labels = widget->findChildren<QLabel *>();
    for (const QLabel *label : labels) {
        texts.append(label->text());
    }
    return texts.join(u'\n');
}

/// Closes a dialog and waits until it is gone.
void closeQuestion(bool accept)
{
    auto *dialog = qobject_cast<QDialog *>(question());
    QVERIFY(dialog != nullptr);
    accept ? dialog->accept() : dialog->reject();
    QTRY_VERIFY(QApplication::activeModalWidget() != dialog);
}

} // namespace

class RequestTest : public QObject
{
    Q_OBJECT

private:
    QTemporaryDir m_files;
    QString m_folder;
    QUuid m_vm;

    [[nodiscard]] VmConfig config() const
    {
        return VmStore::load(m_folder).value_or(VmConfig());
    }

    /// Expects a message with @p text, and closes it.
    static void expectMessage(const QString &text)
    {
        const QWidget *message = question();
        QVERIFY(message != nullptr);
        QVERIFY2(textOf(message).contains(text), qPrintable(textOf(message)));
        closeQuestion(true);
    }

private Q_SLOTS:
    void initTestCase()
    {
        if (Paths::qemuImgBinary().isEmpty() || Paths::qemuBinary().isEmpty()) {
            QSKIP("QEMU is not installed");
        }
        for (const QString &name : {u"a.iso"_s, u"b.iso"_s}) {
            TestSupport::writeTestFile(m_files.filePath(name), QByteArray(65536, 'x'));
        }
        const Result<ProcessOutput> made =
            runProcess(Paths::qemuImgBinary(), {u"create"_s, u"-q"_s, u"-f"_s, u"qcow2"_s, m_files.filePath(u"disk.qcow2"_s), u"8M"_s});
        QVERIFY(made);
        QVERIFY(QDir(m_files.path()).mkpath(u"shared"_s));
        VmManager::CreateRequest request;
        request.options.name = u"one"_s;
        request.options.memoryMiB = 256;
        request.iso = QString();
        VmManager::DiskSource disk;
        disk.sizeBytes = 64LL * 1024 * 1024;
        request.disk = disk;
        const Result<QString> folder = VmManager::create(request);
        QVERIFY2(folder, folder ? "" : qPrintable(folder.error().fullText()));
        m_folder = *folder;
        m_vm = config().uuid;
        QCOMPARE(config().cdroms.size(), 1);
    }

    void arguments_data()
    {
        QTest::addColumn<QString>("arguments");
        QTest::addColumn<Action>("action");
        QTest::addColumn<QStringList>("files");
        const QString vm = u" --vm "_s + Uuid;
        QTest::newRow("nothing") << QString() << Action::Present << QStringList();
        QTest::newRow("a file") << u"x.pvm"_s << Action::Import << QStringList{u"/work/x.pvm"_s};
        QTest::newRow("files") << u"x.pvm ../y.ova /z.vmx /z.vmx"_s << Action::Import << QStringList{u"/work/x.pvm"_s, u"/y.ova"_s, u"/z.vmx"_s};
        QTest::newRow("address") << u"file:///a%20b.pvm"_s << Action::Import << QStringList{u"/a b.pvm"_s};
        QTest::newRow("name like an option") << u"-- --send"_s << Action::Import << QStringList{u"/work/--send"_s};
        QTest::newRow("new") << u"--new-vm /a.iso"_s << Action::NewVm << QStringList{u"/a.iso"_s};
        QTest::newRow("insert") << u"--insert /a.iso"_s + vm << Action::InsertMedium << QStringList{u"/a.iso"_s};
        QTest::newRow("attach") << u"--attach /a.qcow2"_s + vm << Action::AttachDisk << QStringList{u"/a.qcow2"_s};
        QTest::newRow("share") << u"--share /a"_s + vm << Action::ShareFolder << QStringList{u"/a"_s};
        QTest::newRow("send") << u"--send /a /b"_s + vm << Action::SendFiles << QStringList{u"/a"_s, u"/b"_s};
        QTest::newRow("show") << u"--show"_s + vm << Action::ShowVm << QStringList();
        QTest::newRow("start") << u"--start"_s + vm << Action::StartVm << QStringList();
    }

    void arguments()
    {
        QFETCH(QString, arguments);
        QFETCH(Action, action);
        QFETCH(QStringList, files);
        const Result<OpenRequest> request = OpenRequest::read(QStringList{u"program"_s} + arguments.split(u' ', Qt::SkipEmptyParts), u"/work"_s);
        QVERIFY2(request, request ? "" : qPrintable(request.error().message));
        QCOMPARE(request->action, action);
        QCOMPARE(request->files, files);
        QCOMPARE(!request->vm.isNull(), arguments.contains("--vm"_L1));
    }

    void wrongArguments_data()
    {
        QTest::addColumn<QStringList>("arguments");
        const QString vm = u"--vm="_s + Uuid;
        QTest::newRow("unknown") << QStringList{u"--frobnicate"_s};
        QTest::newRow("two") << QStringList{u"--insert"_s, u"--share"_s, vm, u"/a"_s};
        QTest::newRow("no vm") << QStringList{u"--insert"_s, u"/a"_s};
        QTest::newRow("bad vm") << QStringList{u"--insert"_s, u"--vm=one"_s, u"/a"_s};
        QTest::newRow("no file") << QStringList{u"--insert"_s, vm};
        QTest::newRow("too many") << QStringList{u"--insert"_s, vm, u"/a"_s, u"/b"_s};
        QTest::newRow("far too many") << QStringList{u"--send"_s, vm} + QStringList(OpenRequest::MaxFiles + 1, u"/a"_s);
        QTest::newRow("a file with show") << QStringList{u"--show"_s, vm, u"/a"_s};
        QTest::newRow("empty name") << QStringList{QString()};
        QTest::newRow("elsewhere") << QStringList{u"file://server/a"_s};
    }

    void wrongArguments()
    {
        QFETCH(QStringList, arguments);
        QVERIFY(!OpenRequest::read(QStringList{u"program"_s} + arguments, u"/work"_s));
    }

    void requests()
    {
        VmMonitor monitor;
        MainWindow window(&monitor);
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.show();
        monitor.start();
        const auto ask = [&](Action action, const QString &name) {
            window.handle(OpenRequest{.action = action, .vm = m_vm, .files = {m_files.filePath(name)}});
        };

        // It waits for the list, and then puts the file in the empty drive at once (O4).
        ask(Action::InsertMedium, u"a.iso"_s);
        QTRY_COMPARE_WITH_TIMEOUT(config().cdroms.constFirst().file, m_files.filePath(u"a.iso"_s), 10000);
        QCOMPARE(window.selectedFolder(), m_folder);
        QTRY_VERIFY(monitor.find(m_folder) != nullptr && !monitor.find(m_folder)->vm.config->cdroms.constFirst().file.isEmpty());

        // Another file only after a question.
        ask(Action::InsertMedium, u"b.iso"_s);
        QVERIFY(question() != nullptr);
        QVERIFY(textOf(question()).contains(u"a.iso"_s));
        closeQuestion(false);
        QCOMPARE(config().cdroms.constFirst().file, m_files.filePath(u"a.iso"_s));

        // The page with the folders, where nothing is saved yet (DOL-7).
        ask(Action::ShareFolder, u"shared"_s);
        QVERIFY(qobject_cast<SettingsDialog *>(question()) != nullptr);
        // WIN-30: what comes now waits until the window is closed.
        ask(Action::NewVm, u"a.iso"_s);
        window.handle(OpenRequest{.action = Action::Import, .files = {m_files.filePath(u"gone.pvm"_s), m_files.filePath(u"shared"_s)}});
        QTest::qWait(700);
        QVERIFY(qobject_cast<SettingsDialog *>(QApplication::activeModalWidget()) != nullptr);
        closeQuestion(false);
        QVERIFY(config().sharedFolders.isEmpty());

        auto *wizard = qobject_cast<NewVmWizard *>(question());
        QVERIFY(wizard != nullptr);
        QCOMPARE(wizard->findChild<KUrlRequester *>(u"file"_s)->url().toLocalFile(), m_files.filePath(u"a.iso"_s));
        closeQuestion(false);
        expectMessage(u"gone.pvm does not exist"_s);
        expectMessage(u"is not a file"_s);

        // An image that nobody uses yet: itself or a copy (O5).
        ask(Action::AttachDisk, u"disk.qcow2"_s);
        QWidget *offer = question();
        QVERIFY(offer != nullptr);
        QCOMPARE(offer->objectName(), u"offerimage"_s);
        QVERIFY(offer->findChild<QRadioButton *>(u"inplace"_s)->isChecked());
        closeQuestion(false);
        closeQuestion(false);

        // DOL-6.
        window.handle(OpenRequest{.action = Action::AttachDisk, .vm = m_vm, .files = {QDir(m_folder).filePath(config().disks.constFirst().file)}});
        expectMessage(u"is used by one already"_s);

        ask(Action::SendFiles, u"a.iso"_s);
        expectMessage(u"does not run"_s);
        window.handle(OpenRequest{.action = Action::ShowVm, .vm = QUuid::createUuid()});
        expectMessage(u"not there any more"_s);
        window.handle(OpenRequest::read(QStringList{u"program"_s, u"--frobnicate"_s}, u"/"_s));
        expectMessage(u"frobnicate"_s);
        window.close();
    }
};

int main(int argc, char **argv)
{
    const QTemporaryDir host;
    qputenv("PLASMA_VM_HOST_ROOT", host.path().toUtf8());
    qputenv("CANBERRA_DRIVER", "null");
    qputenv("PULSE_SERVER", "unix:/nonexistent");
    qputenv("PIPEWIRE_REMOTE", "nonexistent");
    // Nothing of the user's is read or changed. This must happen before Qt looks at it.
    const QTemporaryDir home;
    const QByteArray path = home.path().toLocal8Bit();
    qputenv("HOME", path);
    qputenv("XDG_CONFIG_HOME", QByteArray(path + "/.config"));
    qputenv("XDG_CACHE_HOME", QByteArray(path + "/.cache"));
    qputenv("XDG_DATA_HOME", QByteArray(path + "/.local/share"));
    qputenv("XDG_STATE_HOME", QByteArray(path + "/.local/state"));
    qputenv("PLASMA_VM_UNIT_PREFIX", QByteArray("plasma-vm-requesttest" + QByteArray::number(::getpid()) + "-"));
    qputenv("PLASMA_VM_LAUNCHER", PVM_LAUNCHER_BINARY);
    qputenv("PLASMA_VM_CLI", PVM_CLI_BINARY);
    qputenv("PLASMA_VM_WALLET_BUS", "unix:path=/nonexistent");
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QPA_PLATFORMTHEME", "");
    qputenv("OSINFO_SYSTEM_DIR", PVM_TEST_OSINFO_DIR);
    qputenv("LANGUAGE", "en");
    qputenv("LC_ALL", "C.UTF-8");
    QApplication application(argc, argv);
    KLocalizedString::setApplicationDomain("plasma-virtual-machines");
    QApplication::setApplicationName(u"plasma-virtual-machines"_s);
    RequestTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "requesttest.moc"
