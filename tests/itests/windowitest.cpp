// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "itestsupport.h"

#include "lifecycle/vmmonitor.h"
#include "mainwindow.h"
#include "newvmwizard.h"
#include "osselector.h"
#include "overviewpage.h"
#include "screentab.h"
#include "screenwidget.h"
#include "screenwindow.h"
#include "serialtab.h"
#include "snapshotstab.h"
#include "vmlistmodel.h"

#include <KActionCollection>
#include <KLocalizedString>
#include <KMessageDialog>
#include <KMessageWidget>
#include <KParts/ReadOnlyPart>
#include <KPluginMetaData>
#include <KUrlRequester>
#include <kde_terminal_interface.h>

#include <QApplication>
#include <QCheckBox>
#include <QFile>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QTabWidget>
#include <QTest>
#include <QTreeView>
#include <QTreeWidget>

#include <memory>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;
using namespace PlasmaVm::ITest;

namespace
{

const QRegularExpression LoginPrompt(u"login: "_s);

void picture(QWidget &widget, const QString &name)
{
    const QString folder = qEnvironmentVariable("PVM_PICTURE_DIR");
    if (!folder.isEmpty()) {
        widget.grab().save(folder + u'/' + name + u".png"_s);
    }
}

/// The application as main() puts it together.
struct Application {
    Application()
        : window(&monitor)
    {
        monitor.start();
        window.show();
    }
    [[nodiscard]] QAction *action(const QString &name) const
    {
        return window.actionCollection()->action(name);
    }
    [[nodiscard]] VmState state() const
    {
        const VmEntry *entry = monitor.find(window.selectedFolder());
        return entry != nullptr ? entry->state() : VmState::Stopped;
    }
    /// Chooses a VM in the list, which can have those of other tests as well.
    [[nodiscard]] bool select(const QString &name)
    {
        auto *list = window.findChild<QTreeView *>(u"vmlist"_s);
        return QTest::qWaitFor(
            [&] {
                for (int row = 0; row < list->model()->rowCount(); ++row) {
                    const QModelIndex index = list->model()->index(row, 0);
                    if (index.data(VmListModel::PathRole).toString().endsWith(u'/' + name)) {
                        list->setCurrentIndex(index);
                    }
                }
                return window.selectedFolder().endsWith(u'/' + name);
            },
            10000);
    }
    void showTab(QWidget *page) const
    {
        window.findChild<QTabWidget *>()->setCurrentWidget(page);
    }

    VmMonitor monitor;
    MainWindow window;
};

/// A key as the platform delivers it: by position.
void press(QWidget *widget, uint linuxCode)
{
    for (const QEvent::Type type : {QEvent::KeyPress, QEvent::KeyRelease}) {
        QKeyEvent event(type, Qt::Key_unknown, Qt::NoModifier, linuxCode + 8, 0, 0);
        QApplication::sendEvent(widget, &event);
    }
}

} // namespace

/// The whole application window with real guests.
class WindowITest : public QObject
{
    Q_OBJECT

private:
    Environment &env = Environment::instance();

    /// SNAP-2, SNAP-12: the window proposes the running state, shows the picture, and goes back.
    static void snapshotWhileRunning(Application &app)
    {
        auto *tab = app.window.findChild<SnapshotsTab *>();
        app.showTab(tab);
        auto *take = tab->findChild<QPushButton *>(u"take"_s);
        QTRY_VERIFY(take->isEnabled());
        take->click();
        auto *dialog = tab->findChild<SnapshotDialog *>();
        QVERIFY(dialog != nullptr);
        const auto *state = dialog->findChild<QCheckBox *>(u"state"_s);
        QTRY_VERIFY(state->isEnabled() && state->isChecked());
        dialog->accept();
        auto *tree = tab->findChild<QTreeWidget *>(u"snapshots"_s);
        QTRY_COMPARE_WITH_TIMEOUT(tree->topLevelItemCount(), 1, 60000);
        QTRY_VERIFY(app.state() == VmState::Running);
        tree->setCurrentItem(tree->topLevelItem(0));
        const auto *image = tab->findChild<QLabel *>(u"picture"_s);
        QTRY_VERIFY(!image->pixmap().isNull());
        picture(app.window, u"snapshots-running"_s);
        auto *restore = tab->findChild<QPushButton *>(u"restore"_s);
        QTRY_VERIFY(restore->isEnabled());
        restore->click();
        auto *question = tab->findChild<KMessageDialog *>();
        QVERIFY(question != nullptr);
        question->done(KMessageDialog::PrimaryAction);
        QTRY_VERIFY(!restore->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(restore->isEnabled(), 60000);
        const auto *failure = app.window.findChild<KMessageDialog *>();
        QVERIFY2(failure == nullptr, qPrintable(failure != nullptr ? failure->findChild<QLabel *>()->text() : QString()));
        QTRY_VERIFY(app.state() == VmState::Running);
    }

private Q_SLOTS:
    void initTestCase()
    {
        ITEST_REQUIRE_ENVIRONMENT();
    }

    void cleanup()
    {
        env.stopAll();
    }

    void cleanupTestCase()
    {
        env.destroyAll();
    }

    // WIN-1, WIN-3, WIN-5, SCR-1, SCR-4, SET-2: one VM through its life, from the window and
    // from the command line in turn.
    void lifeOfOneMachine()
    {
        const Status made = env.createVm(u"win"_s, {});
        QVERIFY2(made.has_value(), qPrintable(made ? QString() : made.error().fullText()));
        auto app = std::make_unique<Application>();
        QTRY_VERIFY(app->window.selectedFolder().endsWith(u"/win"_s));
        auto *screenTab = app->window.findChild<ScreenTab *>();
        app->showTab(screenTab);
        app->action(u"vm_start"_s)->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(app->state() == VmState::Running, 60000);
        QTRY_VERIFY_WITH_TIMEOUT(!screenTab->picture().isNull(), 20000);
        QVERIFY(app->action(u"screen_save"_s)->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(env.waitForLog(u"win"_s, LoginPrompt, 1), env.bootTimeoutMs());
        QTRY_VERIFY(app->window.findChild<KMessageWidget *>(u"tablet"_s)->isHidden());

        Result<SerialSession> shell = SerialSession::open(u"win"_s);
        QVERIFY(shell.has_value());
        QCOMPARE(shell->run(u"systemctl stop getty@tty1.service; clear > /dev/tty1; (head -n 1 < /dev/tty1 > /tmp/typed &); sleep 1"_s).value_or(-1), 0);
        auto *screen = screenTab->findChild<ScreenWidget *>();
        constexpr uint KeyH = 35;
        constexpr uint KeyI = 23;
        constexpr uint KeyEnter = 28;
        for (const uint code : {KeyH, KeyI, KeyEnter}) {
            press(screen, code);
        }
        QTest::qWait(500);
        QString text;
        QVERIFY(shell->run(u"cat /tmp/typed"_s, &text).has_value());
        QVERIFY2(text.contains(u"hi"_s), qPrintable(text));
        // A client that stays connected without reading would block the guest's console, and
        // with it the shutdown below.
        shell = fail(ErrorCode::Io, {});
        QTest::qWait(300);
        picture(app->window, u"running"_s);

        // Changes made elsewhere, and by the window.
        QCOMPARE(env.tool({u"pause"_s, u"win"_s}).exitCode, 0);
        QTRY_VERIFY(app->state() == VmState::Paused);
        QVERIFY(!app->action(u"vm_pause"_s)->isEnabled());
        app->action(u"vm_resume"_s)->trigger();
        QTRY_VERIFY(app->state() == VmState::Running);
        snapshotWhileRunning(*app);
        if (QTest::currentTestFailed()) {
            return;
        }
        app->showTab(screenTab);
        QTRY_VERIFY_WITH_TIMEOUT(!screenTab->picture().isNull(), 20000);
        QCOMPARE(env.tool({u"set"_s, u"win"_s, u"cpus"_s, u"1"_s}).exitCode, 0);
        auto *problem = app->window.findChild<OverviewPage *>()->findChild<KMessageWidget *>(u"problem"_s);
        QTRY_VERIFY(problem->text().contains(u"next start"_s));

        // Closing the window leaves the VM alone; a new one picks it up.
        app.reset();
        QCOMPARE(env.state(u"win"_s), u"running"_s);
        app = std::make_unique<Application>();
        screenTab = app->window.findChild<ScreenTab *>();
        app->showTab(screenTab);
        QTRY_VERIFY_WITH_TIMEOUT(!screenTab->picture().isNull(), 20000);
        QVERIFY(app->state() == VmState::Running);

        app->action(u"vm_shutdown"_s)->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(app->state() == VmState::Stopped, 90000);
        QTRY_VERIFY(app->action(u"vm_start"_s)->isEnabled());
        QVERIFY(screenTab->picture().isNull());
    }

    // SCR-13, SCR-14: the screen moves between the main window, its own window and full screen, and
    // always works.
    void screenInItsOwnWindow()
    {
        const QString iso = env.workDir() + u"/own.iso"_s;
        QVERIFY(writeBootableIso(iso, u"OWN"_s, "hello from the installer\r\n").has_value());
        const Status made = env.createVm(u"own"_s, {u"--iso"_s, iso});
        QVERIFY2(made.has_value(), qPrintable(made ? QString() : made.error().fullText()));
        Application app;
        QVERIFY(app.select(u"own"_s));
        auto *tab = app.window.findChild<ScreenTab *>();
        app.showTab(tab);
        QVERIFY(!app.action(u"screen_fullscreen"_s)->isEnabled());
        app.action(u"vm_start"_s)->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(!tab->picture().isNull(), 60000);
        const auto own = []() -> ScreenWindow * {
            const QList<QWidget *> widgets = QApplication::topLevelWidgets();
            for (QWidget *widget : widgets) {
                if (auto *window = qobject_cast<ScreenWindow *>(widget); window != nullptr && window->isVisible()) {
                    return window;
                }
            }
            return nullptr;
        };
        for (int round = 0; round < 3; ++round) {
            app.action(u"screen_window"_s)->trigger();
            QVERIFY(own() != nullptr);
            QTRY_VERIFY_WITH_TIMEOUT(!own()->tab()->picture().isNull(), 20000);
            QVERIFY(tab->picture().isNull());
            QVERIFY(tab->findChild<QPushButton *>(u"return"_s)->isVisible());
            QVERIFY(app.action(u"screen_window"_s)->isChecked());
            // What is chosen there also holds here afterwards.
            const Scaling scaling = round % 2 == 0 ? Scaling::Fit : Scaling::RealSize;
            own()->tab()->setScaling(scaling);
            if (round == 1) {
                own()->findChild<QAction *>(u"return"_s)->trigger();
            } else {
                tab->findChild<QPushButton *>(u"return"_s)->click();
            }
            QVERIFY(own() == nullptr);
            QTRY_VERIFY_WITH_TIMEOUT(!tab->picture().isNull(), 20000);
            QCOMPARE(tab->preferences().scaling, scaling);
        }
        app.action(u"screen_fullscreen"_s)->trigger();
        QVERIFY(own() != nullptr && own()->isFullScreen());
        QTRY_VERIFY_WITH_TIMEOUT(!own()->tab()->picture().isNull(), 20000);
        // The end of the VM ends full screen as well.
        QCOMPARE(env.tool({u"stop"_s, u"own"_s, u"--force"_s}).exitCode, 0);
        QTRY_VERIFY_WITH_TIMEOUT(own() == nullptr, 20000);
        QTRY_VERIFY(app.state() == VmState::Stopped);
    }

    // SCR-25: another screen has a window of its own, and exists for the guest as long as that is open.
    void otherScreens()
    {
        const Status made = env.createVm(u"heads"_s, {u"--video"_s, u"virtio"_s});
        QVERIFY2(made.has_value(), qPrintable(made ? QString() : made.error().fullText()));
        QCOMPARE(env.tool({u"set"_s, u"heads"_s, u"screens"_s, u"2"_s}).exitCode, 0);
        Application app;
        QVERIFY(app.select(u"heads"_s));
        auto *tab = app.window.findChild<ScreenTab *>();
        app.showTab(tab);
        QAction *second = app.action(u"screen_2"_s);
        QVERIFY(!app.action(u"screen_others"_s)->isEnabled());
        app.action(u"vm_start"_s)->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(env.waitForLog(u"heads"_s, LoginPrompt, 1), env.bootTimeoutMs());
        QTRY_VERIFY(!tab->picture().isNull());
        QTRY_VERIFY(app.action(u"screen_others"_s)->isEnabled());
        QVERIFY(second->isVisible() && !app.action(u"screen_3"_s)->isVisible());
        const auto windowOf = [](int console) -> ScreenWindow * {
            const QList<QWidget *> widgets = QApplication::topLevelWidgets();
            for (QWidget *widget : widgets) {
                if (auto *window = qobject_cast<ScreenWindow *>(widget); window != nullptr && window->isVisible() && window->console() == console) {
                    return window;
                }
            }
            return nullptr;
        };
        Result<SerialSession> shell = SerialSession::open(u"heads"_s);
        QVERIFY(shell.has_value());
        const auto outputs = [&shell] {
            QString text;
            (void)shell->run(u"echo COUNT-$(grep -lx connected /sys/class/drm/card*-Virtual-*/status | wc -l)-"_s, &text);
            static const QRegularExpression line(u"COUNT-(\\d+)-"_s);
            return line.match(text).captured(1).toInt();
        };
        QCOMPARE(outputs(), 1);
        for (int round = 0; round < 2; ++round) {
            second->trigger();
            QVERIFY(windowOf(1) != nullptr && second->isChecked());
            QVERIFY(windowOf(1)->windowTitle().contains(u'2'));
            // A text console chooses a size that both screens know. That each is offered its own size is
            // tested in itest-desktop.
            QTRY_VERIFY_WITH_TIMEOUT(!windowOf(1)->tab()->picture().isNull(), 15000);
            // The first one goes on, also when it moves to a window of its own.
            QVERIFY(!tab->picture().isNull());
            QTRY_COMPARE_WITH_TIMEOUT(outputs(), 2, 10000);
            app.action(u"screen_window"_s)->trigger();
            QTRY_VERIFY(windowOf(0) != nullptr && !windowOf(0)->tab()->picture().isNull());
            QVERIFY(!windowOf(1)->tab()->picture().isNull());
            app.action(u"screen_window"_s)->trigger();
            QTRY_VERIFY(!tab->picture().isNull());
            if (round == 0) {
                windowOf(1)->findChild<QAction *>(u"return"_s)->trigger();
                QVERIFY(windowOf(1) == nullptr && !second->isChecked());
                QTRY_COMPARE_WITH_TIMEOUT(outputs(), 1, 10000);
            }
        }
        shell = fail(ErrorCode::Io, {});
        app.action(u"vm_shutdown"_s)->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(app.state() == VmState::Stopped, 90000);
        QTRY_VERIFY(windowOf(1) == nullptr);
        QVERIFY(!app.action(u"screen_others"_s)->isEnabled());
    }

    // SER-10
    void serialConsole()
    {
        if (!KPluginMetaData(u"kf6/parts/konsolepart"_s).isValid()) {
            QSKIP("Konsole is not installed");
        }
        QVERIFY(env.createVm(u"ser"_s, {}).has_value());
        Application app;
        QTRY_VERIFY(app.monitor.isLoaded());
        // The window comes back with the machine that was selected last.
        app.window.selectVm(env.status(u"ser"_s).value("folder"_L1).toString());
        QTRY_VERIFY(app.window.selectedFolder().endsWith(u"/ser"_s));
        QCOMPARE(env.tool({u"start"_s, u"ser"_s}).exitCode, 0);
        QTRY_VERIFY_WITH_TIMEOUT(env.waitForLog(u"ser"_s, LoginPrompt, 1), env.bootTimeoutMs());
        QTRY_VERIFY(app.state() == VmState::Running);
        auto *serial = app.window.findChild<SerialTab *>();
        app.showTab(serial);
        auto *part = serial->findChild<KParts::ReadOnlyPart *>();
        QVERIFY(part != nullptr);
        auto *terminal = qobject_cast<TerminalInterface *>(part);
        QVERIFY(terminal != nullptr);
        QTRY_VERIFY(terminal->terminalProcessId() > 0);
        QFile command(u"/proc/%1/comm"_s.arg(terminal->terminalProcessId()));
        QVERIFY(command.open(QIODevice::ReadOnly));
        QCOMPARE(command.readAll().trimmed(), "plasma-vm");
        QTest::qWait(500);
        terminal->sendInput(u"nosuchuser\r"_s);
        QTRY_VERIFY_WITH_TIMEOUT(env.waitForLog(u"ser"_s, QRegularExpression(u"login: nosuchuser"_s), 1), 20000);
        picture(app.window, u"serial"_s);

        // The guest ends, so does the terminal, and the tab says so.
        const QPointer<KParts::ReadOnlyPart> guard(part);
        QCOMPARE(env.tool({u"stop"_s, u"ser"_s, u"--force"_s}).exitCode, 0);
        QTRY_VERIFY(app.state() == VmState::Stopped);
        QTRY_VERIFY(guard.isNull());
    }

    // WIZ-2: from an ISO file to a running installer, with the wizard's defaults.
    void wizardBootsTheInstaller()
    {
        const QString iso = env.workDir() + u"/installer.iso"_s;
        QVERIFY(writeBootableIso(iso, u"INSTALLER"_s, "hello from the installer\r\n").has_value());
        Application app;
        QTRY_VERIFY(app.monitor.isLoaded());
        app.action(u"vm_new"_s)->trigger();
        auto *wizard = app.window.findChild<NewVmWizard *>();
        QVERIFY(wizard != nullptr);
        wizard->findChild<KUrlRequester *>(u"file"_s)->setText(iso);
        const auto isValid = [wizard] {
            return wizard->isValid(wizard->currentPage());
        };
        QTRY_VERIFY_WITH_TIMEOUT(isValid(), 60000);
        wizard->next();
        QTRY_VERIFY_WITH_TIMEOUT(wizard->findChild<OsSelector *>(u"system"_s)->isEnabled(), 60000);
        wizard->findChild<QLineEdit *>(u"name"_s)->setText(u"fromiso"_s);
        QTRY_VERIFY_WITH_TIMEOUT(isValid(), 60000);
        wizard->next();
        QTRY_VERIFY_WITH_TIMEOUT(isValid(), 60000);
        wizard->next();
        QTRY_VERIFY(isValid());
        wizard->next();
        wizard->accept();
        QTRY_VERIFY(app.window.selectedFolder().endsWith(u"/fromiso"_s));
        env.adopt(u"fromiso"_s);
        QTRY_VERIFY_WITH_TIMEOUT(app.state() == VmState::Running, 60000);
        QTRY_VERIFY_WITH_TIMEOUT(env.waitForLog(u"fromiso"_s, QRegularExpression(u"hello from the installer"_s), 1), 60000);
        auto *screenTab = app.window.findChild<ScreenTab *>();
        QVERIFY(screenTab->isVisible());
        QTRY_VERIFY(!screenTab->picture().isNull());
    }
};

int main(int argc, char **argv)
{
    // Message boxes play a sound; nobody wants to hear the tests.
    qputenv("CANBERRA_DRIVER", "null");
    qputenv("PULSE_SERVER", "unix:/nonexistent");
    qputenv("PIPEWIRE_REMOTE", "nonexistent");
    // Must happen before Qt looks at the environment.
    const QProcessEnvironment environment = Environment::instance().toolEnvironment();
    const QStringList names = environment.keys();
    for (const QString &name : names) {
        qputenv(name.toLocal8Bit().constData(), environment.value(name).toLocal8Bit());
    }
    qputenv("QT_QPA_PLATFORM", "offscreen");
    // The whole database takes minutes to read with the settings of the sanitizer for this suite.
    qputenv("OSINFO_SYSTEM_DIR", PVM_TEST_OSINFO_DIR);
    qputenv("QT_QPA_PLATFORMTHEME", "");
    qputenv("LANGUAGE", "en");
    QApplication application(argc, argv);
    KLocalizedString::setApplicationDomain("plasma-virtual-machines");
    QApplication::setApplicationName(u"plasma-virtual-machines"_s);
    QIcon::setThemeName(u"breeze"_s);
    WindowITest test;
    return QTest::qExec(&test, argc, argv);
}

#include "windowitest.moc"
