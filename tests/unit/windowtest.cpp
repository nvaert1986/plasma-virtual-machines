// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Window tests with invented virtual machines, without a visible display (TST-11). When
// PVM_PICTURE_DIR is set, pictures of the windows are saved there.

#include "browsedialog.h"
#include "capturedialog.h"
#include "clipboardbridge.h"
#include "clonedialog.h"
#include "config/allocator.h"
#include "config/vmstore.h"
#include "diskfilesdialog.h"
#include "diskpassword.h"
#include "dropdown.h"
#include "fakeagent.h"
#include "firststartedit.h"
#include "fortigatestartdialog.h"
#include "grouporderdialog.h"
#include "guestcommanddialog.h"
#include "guestsound.h"
#include "hostcheckdialog.h"
#include "importdialog.h"
#include "inventedcards.h"
#include "inventedhost.h"
#include "inventedmedia.h"
#include "inventedwallet.h"
#include "lifecycle/grouporder.h"
#include "lifecycle/runningconfig.h"
#include "lifecycle/userunits.h"
#include "lifecycle/vmmonitor.h"
#include "linkqualitydialog.h"
#include "linuxinstalledit.h"
#include "mainwindow.h"
#include "manage/encrypteddisks.h"
#include "manage/sharedfolders.h"
#include "manage/vmmanager.h"
#include "manualwindow.h"
#include "networklinkedit.h"
#include "networkmapview.h"
#include "networkmapwindow.h"
#include "newvmwizard.h"
#include "osselector.h"
#include "overviewpage.h"
#include "physicaldiskdialog.h"
#include "profile/profile.h"
#include "qemu/commandline.h"
#include "qemu/qemuimg.h"
#include "qmp/qmpsession.h"
#include "registry/localaccess.h"
#include "screenbar.h"
#include "screenfollower.h"
#include "screenpreferences.h"
#include "screentab.h"
#include "screenwidget.h"
#include "screenwindow.h"
#include "serialtab.h"
#include "settingsdialog.h"
#include "sharedfoldersedit.h"
#include "sizeedit.h"
#include "snapshot/autosnapshots.h"
#include "snapshotstab.h"
#include "testsupport.h"
#include "trayicon.h"
#include "typetextdialog.h"
#include "unattended/firststart.h"
#include "unattended/isowriter.h"
#include "unattended/unattendedinstall.h"
#include "unattendededit.h"
#include "usageview.h"
#include "usbdevicesedit.h"
#include "util/background.h"
#include "util/fileio.h"
#include "util/paths.h"
#include "vmlistmodel.h"

#include <KAcceleratorManager>
#include <KActionCollection>
#include <KActionMenu>
#include <KConfigGroup>
#include <KLocalizedString>
#include <KMessageDialog>
#include <KMessageWidget>
#include <KNewPasswordDialog>
#include <KPageWidget>
#include <KPageWidgetModel>
#include <KPasswordDialog>
#include <KPasswordLineEdit>
#include <KSharedConfig>
#include <KUrlRequester>

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QAccessible>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMetaMethod>
#include <QMimeData>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressDialog>
#include <QPushButton>
#include <QRadioButton>
#include <QScopeGuard>
#include <QShortcut>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTimeZone>
#include <QTreeView>
#include <QTreeWidget>
#include <QUrl>
#include <QWheelEvent>

#include <linux/input-event-codes.h>
#include <unistd.h>

#include <atomic>
#include <type_traits>

using namespace Qt::StringLiterals;
using namespace PlasmaVm;

namespace
{

const QString DiskPassword = u"correct horse 7"_s;
const QString OtherPassword = u"battery staple 8"_s;

constexpr qint64 MiB = 1024LL * 1024;
/// Newer versions of Qt want the first, and older ones know only the second.
using DragPosition =
    std::conditional_t<std::is_constructible_v<QDragEnterEvent, QPointF, Qt::DropActions, const QMimeData *, Qt::MouseButtons, Qt::KeyboardModifiers>,
                       QPointF,
                       QPoint>;

void picture(QWidget &widget, const QString &name)
{
    const QString folder = qEnvironmentVariable("PVM_PICTURE_DIR");
    if (!folder.isEmpty()) {
        widget.grab().save(QDir(folder).filePath(name + u".png"_s));
    }
}

VmEntry invented(const QString &name, std::optional<VmState> state)
{
    VmEntry entry;
    entry.vm.folder = u"/nonexistent/"_s + name;
    VmConfig config = TestSupport::sampleConfig();
    config.name = name;
    config.uuid = QUuid::createUuid();
    entry.vm.config = config;
    if (state) {
        VmStatus status;
        status.state = *state;
        entry.status = status;
    }
    return entry;
}

VmManager::DiskSource newDisk(qint64 mebibytes)
{
    VmManager::DiskSource source;
    source.sizeBytes = mebibytes * 1024 * 1024;
    return source;
}

KnownVm known(const QString &folder)
{
    KnownVm vm;
    vm.folder = folder;
    vm.config = VmStore::load(folder).value();
    return vm;
}

/// Shows the page of the settings that has the widget @p name.
void showPageWith(KPageDialog &dialog, const QString &name, const QString &pictureName = {})
{
    const auto *model = qobject_cast<KPageWidgetModel *>(dialog.findChild<KPageWidget *>()->model());
    for (int row = 0; row < model->rowCount(); ++row) {
        KPageWidgetItem *page = model->item(model->index(row, 0));
        if (page->widget()->findChild<QWidget *>(name) != nullptr) {
            dialog.setCurrentPage(page);
        }
    }
    QCoreApplication::processEvents();
    if (!pictureName.isEmpty()) {
        picture(dialog, pictureName);
    }
}

QStringList enabledActions(const MainWindow &window)
{
    QStringList names;
    const QList<QAction *> actions = window.actionCollection()->actions();
    for (const QAction *action : actions) {
        if (action->isEnabled() && action->objectName().startsWith("vm_"_L1)) {
            names.append(action->objectName().mid(3));
        }
    }
    names.sort();
    return names;
}

/// The one open dialog of type T, once it is there.
template<typename T>
T *waitForDialog()
{
    T *found = nullptr;
    (void)QTest::qWaitFor(
        [&found] {
            const QList<QWidget *> widgets = QApplication::topLevelWidgets();
            for (QWidget *widget : widgets) {
                if (T *dialog = qobject_cast<T *>(widget); dialog != nullptr && dialog->isVisible()) {
                    found = dialog;
                    return true;
                }
            }
            return false;
        },
        20000);
    return found;
}

QPushButton *buttonWithText(QWidget *parent, const QString &text)
{
    const QList<QPushButton *> buttons = parent->findChildren<QPushButton *>();
    for (QPushButton *button : buttons) {
        if (button->text().remove(u'&') == text) {
            return button;
        }
    }
    return nullptr;
}

/// Shows every page once: only then its widgets belong to the dialog.
/// A plain QComboBox highlights the wrong item, see DropDown.
bool allListsAreDropDowns(const QWidget &window)
{
    const QList<QComboBox *> lists = window.findChildren<QComboBox *>();
    if (lists.isEmpty()) {
        return false;
    }
    for (const QComboBox *list : lists) {
        if (qobject_cast<const DropDown *>(list) == nullptr) {
            qWarning() << "a plain drop-down list:" << list << "in" << list->parentWidget() << list->window();
            return false;
        }
    }
    return true;
}

void visitPages(KPageDialog &dialog)
{
    const auto *model = qobject_cast<KPageWidgetModel *>(dialog.findChild<KPageWidget *>()->model());
    QVERIFY(model != nullptr);
    KPageWidgetItem *first = dialog.currentPage();
    for (int row = 0; row < model->rowCount(); ++row) {
        KPageWidgetItem *item = model->item(model->index(row, 0));
        dialog.setCurrentPage(item);
        picture(dialog, QString::fromLatin1(dialog.metaObject()->className()).section(u':', -1) + u'-' + QString::number(row));
    }
    // A page only becomes part of the window when it is shown.
    QVERIFY(allListsAreDropDowns(dialog));
    dialog.setCurrentPage(first);
}

} // namespace

class WindowTest : public QObject
{
    Q_OBJECT

private:
    /// Creates a real VM, without starting it, in the isolated home folder.
    static Result<QString> makeVm(const QString &name, bool withCd = false)
    {
        VmManager::CreateRequest request;
        request.options.name = name;
        request.options.memoryMiB = 256;
        request.disk = newDisk(64);
        if (withCd) {
            request.iso = QString();
        }
        return VmManager::create(request);
    }

    static void removeAll()
    {
        QDir(QDir::homePath() + u"/VM"_s).removeRecursively();
        QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + u"/plasma-virtual-machines"_s).removeRecursively();
    }

private Q_SLOTS:
    void init()
    {
        removeAll();
    }

    void cleanup()
    {
        const QList<QWidget *> widgets = QApplication::topLevelWidgets();
        for (QWidget *widget : widgets) {
            QVERIFY2(!widget->isVisible(), qPrintable(QLatin1StringView(widget->metaObject()->className()) + u" was left open: "_s + widget->windowTitle()));
        }
    }

    // WIN-3: only the actions that apply are enabled.
    void actionsFollowTheState_data()
    {
        QTest::addColumn<int>("state");
        QTest::addColumn<QString>("expected");
        QTest::newRow("off")
            << static_cast<int>(VmState::Stopped)
            << u"browse clone delete disks export first_start group import make_template new open_folder rename settings start start_throwaway"_s;
        QTest::newRow("starting") << static_cast<int>(VmState::Starting) << u"group import new open_folder poweroff settings"_s;
        QTest::newRow("running") << static_cast<int>(VmState::Running) << u"capture group import new open_folder pause poweroff reset settings shutdown usb"_s;
        QTest::newRow("paused") << static_cast<int>(VmState::Paused) << u"capture group import new open_folder poweroff reset resume settings usb"_s;
        QTest::newRow("stopping") << static_cast<int>(VmState::Stopping) << u"group import new open_folder poweroff settings"_s;
        QTest::newRow("unknown") << -1 << u"group import new open_folder delete rename"_s;
    }

    void actionsFollowTheState()
    {
        QFETCH(int, state);
        QFETCH(QString, expected);
        VmMonitor monitor([state] {
            VmSnapshot snapshot;
            snapshot.entries.append(invented(u"one"_s, state < 0 ? std::nullopt : std::optional(static_cast<VmState>(state))));
            return snapshot;
        });
        MainWindow window(&monitor);
        QCOMPARE(enabledActions(window), (QStringList{u"import"_s, u"new"_s}));
        monitor.start();
        QTRY_VERIFY(monitor.isLoaded());
        QStringList names = expected.split(u' ');
        names.sort();
        QCOMPARE(enabledActions(window), names);
        QCOMPARE(window.selectedFolder(), u"/nonexistent/one"_s);
    }

    // TRAY-1, TRAY-4: the menu and the number follow the virtual machines.
    void trayMenu()
    {
        TrayIcon tray;
        QCOMPARE(tray.summary(), u"No virtual machine is running"_s);
        QVERIFY(tray.menu()->findChild<QMenu *>(u"tray_start"_s) == nullptr);
        tray.setEntries({invented(u"off"_s, VmState::Stopped),
                         invented(u"R&D"_s, VmState::Running),
                         invented(u"asleep"_s, VmState::Paused),
                         invented(u"broken"_s, std::nullopt)});
        QCOMPARE(tray.summary(), u"2 virtual machines are running:\nR&D\nasleep"_s);
        QStringList texts;
        const QList<QAction *> actions = tray.menu()->actions();
        for (const QAction *action : actions) {
            texts.append(action->text());
            if (action->menu() != nullptr) {
                const QList<QAction *> inner = action->menu()->actions();
                for (const QAction *item : inner) {
                    texts.append(u"> "_s + item->text());
                }
            }
        }
        texts.removeAll(QString());
        QCOMPARE(texts,
                 (QStringList{u"Open Plasma Virtual Machines"_s,
                              u"R&&D (Running)"_s,
                              u"> Open"_s,
                              u"> Pause"_s,
                              u"> Shut Down"_s,
                              u"asleep (Paused)"_s,
                              u"> Open"_s,
                              u"> Resume"_s,
                              u"Start"_s,
                              u"> off"_s,
                              u"Quit"_s}));
        const QSignalSpy started(&tray, &TrayIcon::startRequested);
        tray.menu()->findChild<QMenu *>(u"tray_start"_s)->actions().constFirst()->trigger();
        QCOMPARE(started.size(), 1);
        QCOMPARE(started.constFirst().constFirst().toString(), u"/nonexistent/off"_s);
    }

    // The logo is there without an installation, and has the number (WIN-25, TRAY-1).
    void trayPicture()
    {
        const QImage plain = TrayIcon::icon(0).pixmap(QSize(32, 32), 1.0).toImage();
        const QImage two = TrayIcon::icon(2).pixmap(QSize(32, 32), 1.0).toImage();
        QVERIFY(!plain.isNull());
        QCOMPARE(plain.size(), two.size());
        QVERIFY(plain != two);
        QCOMPARE(plain.pixelColor(6, 6), two.pixelColor(6, 6));
        const QString folder = qEnvironmentVariable("PVM_PICTURE_DIR");
        if (!folder.isEmpty()) {
            for (const int size : {16, 22, 32, 64}) {
                QVERIFY(TrayIcon::icon(2).pixmap(QSize(size, size), 1.0).save(QDir(folder).filePath(u"tray-%1.png"_s.arg(size))));
            }
        }
    }

    // TRAY-2, TRAY-3: closing hides the window only while there is a way back.
    void closingGoesToTheTray()
    {
        const auto quitAsBefore = qScopeGuard([] {
            QGuiApplication::setQuitOnLastWindowClosed(true);
        });
        VmMonitor monitor([] {
            return VmSnapshot{};
        });
        TrayIcon tray;
        MainWindow window(&monitor);
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.setTray(&tray);
        QVERIFY(QGuiApplication::quitOnLastWindowClosed());

        tray.setAvailable(true);
        QVERIFY(!QGuiApplication::quitOnLastWindowClosed());
        window.show();
        QVERIFY(!window.close());
        QVERIFY(!window.isVisible());
        Q_EMIT tray.activated();
        QVERIFY(window.isVisible());
        QVERIFY(!window.close());
        tray.menu()->findChild<QAction *>(u"tray_show"_s)->trigger();
        QVERIFY(window.isVisible());

        // The tray goes away while the window is hidden.
        QVERIFY(!window.close());
        tray.setAvailable(false);
        QVERIFY(window.isVisible());
        QVERIFY(QGuiApplication::quitOnLastWindowClosed());
        QVERIFY(window.close());
        QVERIFY(!window.isVisible());
    }

    // WIN-22.
    void processorsComeBeforeMemory()
    {
        const Result<QString> folder = makeVm(u"order"_s);
        QVERIFY(folder.has_value());
        SettingsDialog settings(known(*folder), false, {});
        showPageWith(settings, u"memory"_s, u"processors-first"_s);
        NewVmWizard wizard;
        for (KPageDialog *dialog : {static_cast<KPageDialog *>(&settings), static_cast<KPageDialog *>(&wizard)}) {
            visitPages(*dialog);
            auto *memory = dialog->findChild<QWidget *>(u"memory"_s);
            auto *model = dialog->findChild<QWidget *>(u"cpumodel"_s);
            QVERIFY(memory != nullptr && model != nullptr);
            auto *form = qobject_cast<QFormLayout *>(memory->parentWidget()->layout());
            if (form == nullptr) {
                form = memory->parentWidget()->layout()->findChild<QFormLayout *>();
            }
            QVERIFY(form != nullptr);
            int memoryRow = -1;
            int modelRow = -1;
            QFormLayout::ItemRole role{};
            form->getWidgetPosition(memory, &memoryRow, &role);
            form->getWidgetPosition(model, &modelRow, &role);
            QVERIFY(modelRow >= 0 && modelRow < memoryRow);
        }
    }

    // WIN-1: a machine that is starting reaches its next state without any signal from outside.
    void startingIsFollowed()
    {
        std::atomic<int> reads = 0;
        VmMonitor monitor([&reads] {
            VmSnapshot snapshot;
            snapshot.entries.append(invented(u"one"_s, ++reads < 3 ? VmState::Starting : VmState::Paused));
            return snapshot;
        });
        monitor.start();
        QTRY_VERIFY(monitor.isLoaded());
        QVERIFY(monitor.snapshot().entries.constFirst().state() == VmState::Starting);
        QTRY_VERIFY(monitor.snapshot().entries.constFirst().state() == VmState::Paused);
        const int seen = reads;
        QTest::qWait(1200);
        QCOMPARE(reads.load(), seen);
    }

    // WIN-8: lines of text do not take the Alt keys that menus and tabs need.
    void textTakesNoAltKeys()
    {
        VmMonitor monitor([] {
            VmSnapshot snapshot;
            snapshot.entries.append(invented(u"one"_s, VmState::Stopped));
            return snapshot;
        });
        MainWindow window(&monitor);
        window.show();
        monitor.start();
        QTRY_VERIFY(monitor.isLoaded());
        KAcceleratorManager::manage(&window);
        const QList<QLabel *> labels = window.findChild<OverviewPage *>()->findChildren<QLabel *>();
        QVERIFY(!labels.isEmpty());
        for (const QLabel *label : labels) {
            QVERIFY2(!label->text().contains(u'&'), qPrintable(label->text()));
        }
    }

    // WIN-1, WIN-2: names, states and problems in the list, and the selection survives changes.
    void listAndProblems()
    {
        VmSnapshot snapshot;
        snapshot.entries = {invented(u"alpha"_s, VmState::Running), invented(u"beta"_s, VmState::Stopped)};
        VmEntry damaged;
        damaged.vm.folder = u"/nonexistent/damaged"_s;
        damaged.vm.error = Error{ErrorCode::InvalidConfig, u"vm.json is <b>not</b> valid"_s, {u"line 3"_s}};
        VmEntry copy = invented(u"copy"_s, std::nullopt);
        copy.vm.duplicateUuid = true;
        snapshot.entries += {damaged, copy};
        snapshot.problems.append({u"/nonexistent/disk"_s, u"The location does not exist."_s});
        VmMonitor monitor([&snapshot] {
            return snapshot;
        });
        MainWindow window(&monitor);
        window.show();
        monitor.start();
        QTRY_VERIFY(monitor.isLoaded());
        auto *list = window.findChild<QTreeView *>(u"vmlist"_s);
        const QAbstractItemModel *model = list->model();
        QCOMPARE(model->rowCount(), 5);
        QVERIFY(model->index(0, 0).data().toString().startsWith(u"alpha\n"_s));
        QVERIFY(model->index(0, 0).data().toString().endsWith(u"Running"_s));
        QVERIFY(model->index(2, 0).data().toString().contains(u"Not usable"_s));
        QVERIFY(model->index(4, 0).data().toString().contains(u"Location cannot be read"_s));
        picture(window, u"list"_s);

        auto *overview = window.findChild<OverviewPage *>();
        auto *problem = overview->findChild<KMessageWidget *>(u"problem"_s);
        QVERIFY(problem->isHidden());
        list->setCurrentIndex(model->index(2, 0));
        QVERIFY(!problem->isHidden());
        // The text of a file must not be read as rich text.
        QVERIFY(problem->text().contains(u"&lt;b&gt;not"_s));
        QCOMPARE(problem->actions().size(), 1);
        QVERIFY(!enabledActions(window).contains(u"start"_s));
        list->setCurrentIndex(model->index(3, 0));
        QCOMPARE(problem->actions().constFirst()->text(), u"Give It Its Own Identity"_s);
        picture(window, u"problem"_s);
        QSignalSpy forget(overview, &OverviewPage::removeLocationRequested);
        list->setCurrentIndex(model->index(4, 0));
        QCOMPARE(problem->actions().size(), 1);
        QCOMPARE(window.selectedFolder(), u"/nonexistent/disk"_s);

        // A VM that appears earlier in the list does not change what is selected.
        list->setCurrentIndex(model->index(1, 0));
        snapshot.entries.prepend(invented(u"aaa"_s, VmState::Stopped));
        monitor.refresh();
        QTRY_COMPARE(model->rowCount(), 6);
        QCOMPARE(window.selectedFolder(), u"/nonexistent/beta"_s);
        QCOMPARE(list->currentIndex().row(), 2);
        // The selected one disappears.
        snapshot.entries.removeAt(2);
        monitor.refresh();
        QTRY_COMPARE(model->rowCount(), 5);
        QCOMPARE(window.selectedFolder(), u"/nonexistent/aaa"_s);
        snapshot = {};
        monitor.refresh();
        QTRY_COMPARE(model->rowCount(), 0);
        QVERIFY(window.selectedFolder().isEmpty());
        QCOMPARE(enabledActions(window), (QStringList{u"import"_s, u"new"_s}));
        picture(window, u"empty"_s);
    }

    // WIN-6
    void hostProblems()
    {
        VmMonitor monitor([] {
            return VmSnapshot();
        });
        MainWindow window(&monitor);
        auto *message = window.findChild<KMessageWidget *>(u"host"_s);
        window.showHostProblems({{u"a"_s, {}, CheckLevel::Ok, u"fine"_s, {}}, {u"b"_s, {}, CheckLevel::Info, u"note"_s, {}}});
        QVERIFY(message->isHidden());
        window.showHostProblems({{u"kvm"_s, {}, CheckLevel::Error, u"No KVM."_s, u"Load the module."_s}});
        QVERIFY(!message->isHidden());
        QVERIFY(message->text().contains(u"Load the module."_s));
        QCOMPARE(message->messageType(), KMessageWidget::Error);

        // POL-1: many things at once are easier to read in the dialog.
        QList<CheckResult> many;
        for (int i = 0; i < 5; ++i) {
            many.append({u"check%1"_s.arg(i), u"Part <%1>"_s.arg(i), i == 0 ? CheckLevel::Ok : CheckLevel::Warning, u"Not there."_s, u"Install it."_s});
        }
        window.showHostProblems(many);
        QVERIFY(message->text().contains(u"4 things"_s));
        HostCheckDialog dialog;
        dialog.showResults(many);
        dialog.show();
        picture(dialog, u"hostcheck"_s);
        const auto *text = dialog.findChild<QLabel *>(u"check-check1"_s);
        QVERIFY(text != nullptr && text->text().contains(u"Part &lt;1&gt;"_s) && text->text().contains(u"Install it."_s));
        QSignalSpy checked(&dialog, &HostCheckDialog::checked);
        dialog.findChild<QPushButton *>(u"checkagain"_s)->click();
        QTRY_COMPARE_WITH_TIMEOUT(checked.size(), 1, 30000);
        QVERIFY(dialog.findChild<QLabel *>(u"check-qemu"_s) != nullptr);
    }

    // POL-4.
    void largeLettersInTheDark()
    {
        const Result<QString> folder = makeVm(u"large"_s);
        QVERIFY(folder.has_value());
        const QFont usualFont = QApplication::font();
        const QPalette usualPalette = QApplication::palette();
        const auto restore = qScopeGuard([&] {
            QApplication::setFont(usualFont);
            QApplication::setPalette(usualPalette);
        });
        QFont large = usualFont;
        large.setPointSizeF(usualFont.pointSizeF() * 1.5);
        QApplication::setFont(large);
        QApplication::setPalette(QPalette(QColor(49, 54, 59), QColor(35, 38, 41)));

        SettingsDialog settings(known(*folder), false, {});
        settings.resize(1024, 700);
        settings.show();
        NewVmWizard wizard;
        wizard.resize(1024, 700);
        wizard.show();
        QStringList problems;
        for (KPageDialog *dialog : {static_cast<KPageDialog *>(&settings), static_cast<KPageDialog *>(&wizard)}) {
            const auto *model = qobject_cast<KPageWidgetModel *>(dialog->findChild<KPageWidget *>()->model());
            for (int row = 0; row < model->rowCount(); ++row) {
                dialog->setCurrentPage(model->item(model->index(row, 0)));
                QCoreApplication::processEvents();
                const QString name = QLatin1StringView(dialog->metaObject()->className()).sliced(10) + u'-' + QString::number(row);
                picture(*dialog, u"dark-"_s + name);
                const QSize least = dialog->minimumSizeHint();
                if (least.width() > 1024 || least.height() > 700) {
                    problems.append(u"%1: %2 x %3"_s.arg(name).arg(least.width()).arg(least.height()));
                    for (int other = 0; other < model->rowCount(); ++other) {
                        const QWidget *page = model->item(model->index(other, 0))->widget();
                        problems.append(u"page %1: at least %2 high"_s.arg(other).arg(page->minimumSizeHint().height()));
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join(u'\n')));
    }

    // CIN-1 to CIN-3.
    void firstStart()
    {
        const QTemporaryDir files;
        const QString key = files.filePath(u"key.pub"_s);
        const QString own = files.filePath(u"own.yaml"_s);
        QVERIFY(writeFileAtomic(key, "ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIEXAMPLEEXAMPLEEXAMPLEEXAMPLEEXAMPLEEXAM a@example.org\n").has_value());
        QVERIFY(writeFileAtomic(own, "#cloud-config\nno yaml\n").has_value());
        FirstStartDialog dialog(u"Web Server"_s, true);
        dialog.show();
        const auto line = [&dialog](const QString &name) {
            return dialog.findChild<QLineEdit *>(u"firststart"_s + name);
        };
        auto *problem = dialog.findChild<KMessageWidget *>(u"firststartproblem"_s);
        auto *ok = dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
        QCOMPARE(line(u"computer"_s)->text(), u"web-server"_s);
        QVERIFY(ok->isEnabled());
        line(u"user"_s)->setText(u"sample"_s);
        // Not ready, but no mistake either.
        QVERIFY(!ok->isEnabled() && problem->isHidden());
        dialog.findChild<KPasswordLineEdit *>(u"firststartpassword"_s)->setPassword(u"one"_s);
        dialog.findChild<KPasswordLineEdit *>(u"firststartpasswordagain"_s)->setPassword(u"two"_s);
        QVERIFY(!ok->isEnabled() && !problem->isHidden());
        dialog.findChild<KPasswordLineEdit *>(u"firststartpasswordagain"_s)->setPassword(u"one"_s);
        QVERIFY(ok->isEnabled());
        line(u"address"_s)->setText(u"192.0.2.5/64"_s);
        QVERIFY(!ok->isEnabled() && !problem->isHidden());
        line(u"address"_s)->setText(u"192.0.2.5/24"_s);
        line(u"dns"_s)->setText(u"192.0.2.1, 192.0.2.2"_s);
        dialog.findChild<KUrlRequester *>(u"firststartkey"_s)->setUrl(QUrl::fromLocalFile(key));
        auto *config = dialog.findChild<KUrlRequester *>(u"firststartconfig"_s);
        config->setUrl(QUrl::fromLocalFile(own));
        QVERIFY(!ok->isEnabled() && problem->text().contains(u"Line 2"_s));
        picture(dialog, u"first-start"_s);
        QVERIFY(writeFileAtomic(own, "#cloud-config\npackages: [htop]\n").has_value());
        config->clear();
        config->setUrl(QUrl::fromLocalFile(own));
        QVERIFY(ok->isEnabled() && problem->isHidden());
        const Result<FirstStartData> data = dialog.data();
        QVERIFY(data.has_value() && data->check().has_value());
        QCOMPARE(data->dnsServers.size(), 2);
        QCOMPARE(data->sshKeys.size(), 1);
        QVERIFY(data->ownConfig.contains("htop"));
        const QSignalSpy taken(&dialog, &FirstStartDialog::takeOutRequested);
        dialog.findChild<QPushButton *>(u"firststarttakeout"_s)->click();
        QCOMPARE(taken.size(), 1);
        QVERIFY(!dialog.isVisible());
    }

    // CIN-1: a disk image with a system on it can set itself up.
    void firstStartInTheWizard()
    {
        const QTemporaryDir files;
        const QString image = files.filePath(u"cloud.qcow2"_s);
        QVERIFY(QemuImg::createQcow2(QStandardPaths::findExecutable(u"qemu-img"_s), image, 64 * MiB).has_value());
        NewVmWizard wizard;
        const QSignalSpy created(&wizard, &NewVmWizard::created);
        wizard.show();
        const auto isShown = [&wizard] {
            const auto *model = qobject_cast<KPageWidgetModel *>(wizard.findChild<KPageWidget *>()->model());
            for (int row = 0; row < model->rowCount(); ++row) {
                KPageWidgetItem *item = model->item(model->index(row, 0));
                if (item->name() == u"First Start"_s) {
                    return wizard.isAppropriate(item);
                }
            }
            return false;
        };
        QVERIFY(!isShown());
        wizard.findChild<QRadioButton *>(u"import"_s)->click();
        wizard.findChild<KUrlRequester *>(u"file"_s)->setText(image);
        QTRY_VERIFY_WITH_TIMEOUT(wizard.isValid(wizard.currentPage()), 60000);
        QVERIFY(isShown());
        wizard.next();
        auto *system = wizard.findChild<OsSelector *>(u"system"_s);
        QTRY_VERIFY_WITH_TIMEOUT(system->isEnabled(), 60000);
        system->setCurrentId(u"linux"_s);
        wizard.findChild<QLineEdit *>(u"name"_s)->setText(u"cloud_1"_s);
        QTRY_VERIFY(wizard.isValid(wizard.currentPage()));
        wizard.next();
        // A page has its fields as soon as it was shown.
        const auto *edit = wizard.findChild<FirstStartEdit *>();
        QVERIFY(edit != nullptr);
        edit->findChild<QCheckBox *>(u"firststart"_s)->click();
        QCOMPARE(edit->findChild<QLineEdit *>(u"firststartcomputer"_s)->text(), u"cloud-1"_s);
        edit->findChild<QLineEdit *>(u"firststartuser"_s)->setText(u"sample"_s);
        QVERIFY(!wizard.isValid(wizard.currentPage()));
        for (const QString &field : {u"firststartpassword"_s, u"firststartpasswordagain"_s}) {
            edit->findChild<KPasswordLineEdit *>(field)->setPassword(DiskPassword);
        }
        QVERIFY(wizard.isValid(wizard.currentPage()));
        picture(wizard, u"wizard-first-start"_s);
        visitPages(wizard);
        QTRY_VERIFY(wizard.isValid(wizard.currentPage()));
        wizard.findChild<QCheckBox *>(u"start"_s)->setChecked(false);
        wizard.accept();
        QTRY_COMPARE_WITH_TIMEOUT(created.size(), 1, 60000);
        const QString folder = created.at(0).at(0).toString();
        QVERIFY(FirstStart::isPending(folder));
        const Result<VmConfig> config = VmStore::load(folder);
        QVERIFY(config.has_value());
        QCOMPARE(config->cdroms.size(), 1);
        // The disc is nothing to start from.
        QCOMPARE(Allocator::bootOrder(*config), QStringList{u"disk0"_s});
    }

    // UNL-1, UNL-2.
    void linuxInstallInTheWizard()
    {
        const QTemporaryDir files;
        const QString iso = files.filePath(u"fedora.iso"_s);
        QByteArray image = *IsoWriter::make(u"X"_s, {{u"a"_s, "a"}}, QDateTime::currentDateTimeUtc());
        image.replace((16 * 2048) + 40, 32, QByteArray("Fedora-E-dvd-x86_64-45").leftJustified(32, ' '));
        TestSupport::writeTestFile(iso, image);
        NewVmWizard wizard;
        const QSignalSpy created(&wizard, &NewVmWizard::created);
        wizard.show();
        wizard.findChild<QRadioButton *>(u"iso"_s)->click();
        wizard.findChild<KUrlRequester *>(u"file"_s)->setText(iso);
        QTRY_VERIFY_WITH_TIMEOUT(wizard.isValid(wizard.currentPage()), 60000);
        wizard.next();
        auto *system = wizard.findChild<OsSelector *>(u"system"_s);
        QTRY_VERIFY_WITH_TIMEOUT(system->isEnabled(), 60000);
        system->setCurrentId(u"linux"_s);
        wizard.findChild<QLineEdit *>(u"name"_s)->setText(u"fedora_1"_s);
        QTRY_VERIFY(wizard.isValid(wizard.currentPage()));
        wizard.next();
        const auto *edit = wizard.findChild<LinuxInstallEdit *>();
        QVERIFY(edit != nullptr && edit->isVisible());
        edit->findChild<QCheckBox *>(u"linuxinstall"_s)->click();
        edit->findChild<QLineEdit *>(u"linuxuser"_s)->setText(u"sample"_s);
        QVERIFY(!wizard.isValid(wizard.currentPage()));
        for (const QString &field : {u"linuxpassword"_s, u"linuxpasswordagain"_s}) {
            edit->findChild<KPasswordLineEdit *>(field)->setPassword(DiskPassword);
        }
        QTRY_VERIFY(wizard.isValid(wizard.currentPage()));
        picture(wizard, u"wizard-linux"_s);
        visitPages(wizard);
        QTRY_VERIFY(wizard.isValid(wizard.currentPage()));
        wizard.findChild<QCheckBox *>(u"start"_s)->setChecked(false);
        wizard.accept();
        QTRY_COMPARE_WITH_TIMEOUT(created.size(), 1, 60000);
        const QString folder = created.at(0).at(0).toString();
        QVERIFY(UnattendedInstall::isInstalling(folder));
        // Neither the password nor anything with it outside the disc.
        for (const QString &file : QDir(folder).entryList(QDir::Files)) {
            QVERIFY2(!readFileLimited(QDir(folder).filePath(file), 64LL * MiB).value_or(QByteArray()).contains(DiskPassword.toUtf8()), qPrintable(file));
        }
    }

    // WIZ-13.
    void connectionBefore()
    {
        TestSupport::writeFirmware(QDir::homePath() + u"/fw"_s);
        qputenv("PLASMA_VM_FIRMWARE_DIRS", (QDir::homePath() + u"/fw/system"_s).toUtf8());
        const auto restore = qScopeGuard([] {
            qunsetenv("PLASMA_VM_FIRMWARE_DIRS");
        });
        const QTemporaryDir files;
        const QString image = files.filePath(u"old.qcow2"_s);
        QVERIFY(QemuImg::createQcow2(QStandardPaths::findExecutable(u"qemu-img"_s), image, 64 * MiB).has_value());
        const QString drivers = files.filePath(u"virtio-win.iso"_s);
        TestSupport::writeTestFile(drivers, "not really");
        NewVmWizard wizard;
        wizard.show();
        visitPages(wizard);
        auto *before = wizard.findChild<QComboBox *>(u"connectionbefore"_s);
        QVERIFY(!before->isVisible());
        wizard.findChild<QRadioButton *>(u"import"_s)->click();
        QVERIFY(before->isVisible());
        wizard.findChild<KUrlRequester *>(u"file"_s)->setText(image);
        QTRY_VERIFY_WITH_TIMEOUT(wizard.isValid(wizard.currentPage()), 60000);
        picture(wizard, u"wizard-connection-before"_s);
        auto *system = wizard.findChild<OsSelector *>(u"system"_s);
        QTRY_VERIFY_WITH_TIMEOUT(system->isEnabled(), 60000);
        system->setCurrentId(u"win11"_s);
        const auto hardware = [&wizard] {
            return wizard.request().options.hardware;
        };
        const auto choose = [&wizard](const QString &name, DiskBus bus) {
            auto *list = wizard.findChild<QComboBox *>(name);
            const int index = list->findData(static_cast<int>(bus));
            QVERIFY(index >= 0);
            list->setCurrentIndex(index);
        };
        const auto *message = wizard.findChild<KMessageWidget *>(u"devicesmessage"_s);

        // A CD with drivers does not put them in a system that is there already.
        wizard.findChild<KUrlRequester *>(u"driversfile"_s)->setText(drivers);
        QCOMPARE(wizard.request().driversIso.value_or(QString()), drivers);
        QVERIFY(hardware().disk == DiskBus::Sata);
        choose(u"diskbus"_s, DiskBus::VirtioBlk);
        QTRY_VERIFY(message->text().contains(u"has the driver already"_s));
        QVERIFY(!message->text().contains(u"installer"_s));

        choose(u"connectionbefore"_s, DiskBus::Sata);
        QVERIFY(hardware().disk == DiskBus::Sata);
        choose(u"connectionbefore"_s, DiskBus::VirtioBlk);
        QVERIFY(hardware().disk == DiskBus::VirtioBlk && hardware().chipset == Chipset::Q35 && hardware().tpm);
        QVERIFY(wizard.findChild<QComboBox *>(u"diskbus"_s)->currentText().contains(u"recommended"_s));
        QTRY_VERIFY(message->isHidden());
        choose(u"diskbus"_s, DiskBus::Nvme);
        QTRY_VERIFY(!message->isHidden() && message->text().contains(u"VirtIO Block before"_s));

        // The machine type follows, unless the user chose one.
        system->setCurrentId(u"win10"_s);
        choose(u"connectionbefore"_s, DiskBus::Ide);
        QVERIFY(hardware().disk == DiskBus::Ide && hardware().chipset == Chipset::I440fx);
        choose(u"connectionbefore"_s, DiskBus::Nvme);
        QVERIFY(hardware().disk == DiskBus::Nvme && hardware().chipset == Chipset::Q35);

        // An empty disk has no past.
        wizard.findChild<QRadioButton *>(u"empty"_s)->click();
        QVERIFY(!before->isVisible());
        QCOMPARE(hardware(), Profiles::hardware(u"win10"_s, true));
        wizard.reject();
    }

    // APL-1, APL-2.
    void appliance()
    {
        const QTemporaryDir files;
        const QString image = files.filePath(u"fortios.qcow2"_s);
        QVERIFY(QemuImg::createQcow2(QStandardPaths::findExecutable(u"qemu-img"_s), image, 64 * MiB).has_value());
        NewVmWizard wizard;
        const QSignalSpy created(&wizard, &NewVmWizard::created);
        wizard.show();
        wizard.findChild<QRadioButton *>(u"import"_s)->click();
        wizard.findChild<KUrlRequester *>(u"file"_s)->setText(image);
        QTRY_VERIFY_WITH_TIMEOUT(wizard.isValid(wizard.currentPage()), 60000);
        wizard.next();
        auto *system = wizard.findChild<OsSelector *>(u"system"_s);
        QTRY_VERIFY_WITH_TIMEOUT(system->isEnabled(), 60000);
        system->setCurrentId(u"fortigate"_s);
        wizard.findChild<QLineEdit *>(u"name"_s)->setText(u"firewall_1"_s);
        QTRY_VERIFY(wizard.isValid(wizard.currentPage()));
        visitPages(wizard);
        auto *cards = wizard.findChild<QSpinBox *>(u"cards"_s);
        QCOMPARE(cards->value(), 3);
        showPageWith(wizard, u"cards"_s, u"wizard-appliance"_s);
        cards->setValue(4);
        visitPages(wizard);
        QTRY_VERIFY(wizard.isValid(wizard.currentPage()));
        wizard.findChild<QCheckBox *>(u"start"_s)->setChecked(false);
        wizard.accept();
        QTRY_COMPARE_WITH_TIMEOUT(created.size(), 1, 60000);
        const Result<VmConfig> config = VmStore::load(created.at(0).at(0).toString());
        QVERIFY(config.has_value());
        QCOMPARE(config->nics.size(), 4);
        QVERIFY(config->nics.at(0).backend == NicBackend::Passt && config->nics.at(3).backend == NicBackend::Internal);

        FortiGateStartDialog dialog(u"firewall_1"_s, true);
        QSignalSpy takeOut(&dialog, &FortiGateStartDialog::takeOutRequested);
        dialog.show();
        const auto *buttons = dialog.findChild<QDialogButtonBox *>();
        QVERIFY(!buttons->button(QDialogButtonBox::Ok)->isEnabled());
        auto *file = dialog.findChild<KUrlRequester *>(u"fortigateconfig"_s);
        const auto *problem = dialog.findChild<KMessageWidget *>(u"fortigateproblem"_s);
        const QString text = files.filePath(u"first.conf"_s);
        TestSupport::writeTestFile(text, "hostname lab");
        file->setText(text);
        QVERIFY(!problem->isHidden() && !buttons->button(QDialogButtonBox::Ok)->isEnabled());
        const QString good = files.filePath(u"good.conf"_s);
        TestSupport::writeTestFile(good, "config system global\nend\n");
        file->setText(good);
        QVERIFY(problem->isHidden() && buttons->button(QDialogButtonBox::Ok)->isEnabled());
        QVERIFY(dialog.data().disc().has_value());
        picture(dialog, u"fortigate-start"_s);
        for (QPushButton *button : buttons->findChildren<QPushButton *>()) {
            if (buttons->buttonRole(button) == QDialogButtonBox::ResetRole) {
                button->click();
                break;
            }
        }
        QCOMPARE(takeOut.size(), 1);
    }

    // GCM-1, GCM-3.
    void commandInTheGuest()
    {
        QStringList lines;
        GuestCommandDialog dialog(u"test"_s, [&lines](const QString &line, const TaskControl & /*control*/) -> Result<GuestCommand::Outcome> {
            lines.append(line);
            if (line == u"bad"_s) {
                return fail(ErrorCode::WrongState, u"The guest <b>refuses</b>."_s);
            }
            return GuestCommand::Outcome{.exitCode = 4, .output = "\x1b[1mout\x1b[0m", .errors = "problem\n"};
        });
        dialog.show();
        auto *line = dialog.findChild<QLineEdit *>(u"commandline"_s);
        auto *run = dialog.findChild<QPushButton *>(u"commandrun"_s);
        auto *output = dialog.findChild<QPlainTextEdit *>(u"commandoutput"_s);
        auto *message = dialog.findChild<KMessageWidget *>(u"message"_s);
        QVERIFY(!run->isEnabled());
        line->setText(u"ls /"_s);
        QTest::keyClick(line, Qt::Key_Return);
        QTRY_COMPARE(output->toPlainText(), u"> ls /\nout\nproblem\n"_s);
        QVERIFY(message->text().contains(u"exit code 4"_s));
        picture(dialog, u"guest-command"_s);
        line->setText(u"bad"_s);
        run->click();
        QTRY_VERIFY(message->text().contains(u"refuses"_s));
        QVERIFY(!message->text().contains(u"<b>"_s));
        QCOMPARE(lines, (QStringList{u"ls /"_s, u"bad"_s}));
        QVERIFY(run->isEnabled());
    }

    // MAP-1 to MAP-4: the drawing, its list, its menus and the question before something changes.
    void networksInADrawing()
    {
        VmEntry router = invented(u"router"_s, VmState::Running);
        VmEntry client = invented(u"client"_s, VmState::Stopped);
        VmEntry server = invented(u"server"_s, VmState::Stopped);
        const auto card = [](const QString &id, NicBackend backend, const QString &network) {
            NicConfig nic;
            nic.id = id;
            nic.backend = backend;
            (backend == NicBackend::Bridge ? nic.bridge : nic.network) = network;
            return nic;
        };
        router.vm.config->nics = {card(u"net0"_s, NicBackend::Passt, {}), card(u"net1"_s, NicBackend::Internal, u"lab"_s)};
        router.status->captures.append(Capture::State{.nic = u"net0"_s, .file = u"/a.pcap"_s, .started = {}});
        client.vm.config->nics = {card(u"net0"_s, NicBackend::Internal, u"lab"_s), card(u"net1"_s, NicBackend::Internal, u"lab"_s)};
        client.vm.config->nics[0].cable = false;
        client.vm.config->nics[1].port = {.use = PortUse::Vlan, .vlan = 10, .toGuest = {.delayMs = 50}};
        server.vm.config->nics = {card(u"net0"_s, NicBackend::Bridge, u"br0"_s), card(u"net1"_s, NicBackend::None, {})};
        VmSnapshot snapshot;
        snapshot.entries = {router, client, server};
        VmMonitor monitor([snapshot] {
            return snapshot;
        });
        monitor.start();
        QTRY_VERIFY(monitor.isLoaded());
        const QUuid clientId = client.vm.config->uuid;
        const QUuid serverId = server.vm.config->uuid;

        NetworkMapWindow window(&monitor);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *view = window.findChild<NetworkMapView *>(u"map"_s);
        auto *list = window.findChild<QTreeWidget *>(u"maplist"_s);
        QCOMPARE(view->places().size(), 6);
        QCOMPARE(list->topLevelItemCount(), 6);
        QVERIFY(list->topLevelItem(0)->text(4).contains(u"captured"_s));
        QCOMPARE(list->topLevelItem(2)->text(4), u"Unplugged"_s);
        picture(window, u"network-map"_s);
        QVERIFY(view->picture().width() > 400);

        // The keyboard reaches everything, opens the menu and moves things.
        QSignalSpy cards(view, &NetworkMapView::cardMenuRequested);
        view->setFocus();
        QVERIFY(view->select(NetworkMapView::keyOfCard(clientId, u"net0"_s)));
        QTest::keyClick(view, Qt::Key_Return);
        QCOMPARE(cards.size(), 1);
        QVERIFY(QApplication::activePopupWidget() != nullptr);
        QApplication::activePopupWidget()->close();
        const QPointF before = view->places().value(NetworkMap::keyOf(clientId));
        QVERIFY(view->select(NetworkMap::keyOf(clientId)));
        QTest::keyClick(view, Qt::Key_Right, Qt::ControlModifier);
        QCOMPARE(view->places().value(NetworkMap::keyOf(clientId)), before + QPointF(10, 0));
        QTRY_COMPARE(MapPlaces::load().value().places.value(NetworkMap::keyOf(clientId)), before + QPointF(10, 0));

        // What the menus offer.
        const std::unique_ptr<QMenu> menu(window.cardMenu(clientId, u"net0"_s));
        QCOMPARE(menu->findChild<QAction *>(u"mapcable"_s)->text(), u"Plug In"_s);
        QVERIFY(menu->findChild<QAction *>(u"mapquality"_s)->isEnabled());
        QVERIFY(!menu->findChild<QAction *>(u"mapcapture"_s)->isEnabled());
        const std::unique_ptr<QMenu> captured(window.cardMenu(router.vm.config->uuid, u"net0"_s));
        QSignalSpy captures(&window, &NetworkMapWindow::captureRequested);
        captured->findChild<QAction *>(u"mapcapture"_s)->trigger();
        QCOMPARE(captures.size(), 1);
        QCOMPARE(captures.at(0).at(2).toBool(), false);
        const std::unique_ptr<QMenu> machine(window.machineMenu(serverId));
        QCOMPARE(machine->findChild<QMenu *>(u"mapconnect"_s)->actions().size(), 3);
        QSignalSpy starts(&window, &NetworkMapWindow::startRequested);
        machine->findChild<QAction *>(u"mapstart"_s)->trigger();
        QCOMPARE(starts.size(), 1);

        // Dragging the plug of the server to the internal network only asks.
        QSignalSpy asked(view, &NetworkMapView::connectRequested);
        const QPoint plug = view->mapFromScene(view->places().value(NetworkMap::keyOf(serverId)) + QPointF(0, 33));
        const QPoint lab = view->mapFromScene(view->places().value(u"internal:lab"_s));
        QTest::mousePress(view->viewport(), Qt::LeftButton, {}, plug);
        QTest::mouseMove(view->viewport(), (plug + lab) / 2);
        QTest::mouseMove(view->viewport(), lab);
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, {}, lab);
        QCOMPARE(asked.size(), 1);
        QCOMPARE(asked.at(0).at(1).toString(), u"internal:lab"_s);
        auto *question = window.findChild<QDialog *>(u"mapask"_s);
        QVERIFY(question != nullptr);
        // The card that goes nowhere is proposed.
        QCOMPARE(question->findChild<QComboBox *>(u"mapcard"_s)->currentData().toString(), u"net1"_s);
        QCOMPARE(question->findChild<QComboBox *>(u"mapcard"_s)->count(), 3);
        QVERIFY(question->findChild<QSpinBox *>(u"mapvlan"_s)->isVisible());
        picture(*question, u"network-map-question"_s);
        question->reject();
    }

    // LNG-1, LNG-2: everything fits in Dutch too, and the menus and the manual follow the language.
    void dutch()
    {
        const Result<QString> folder = makeVm(u"dutch"_s);
        QVERIFY(folder.has_value());
        if (qgetenv("LC_MESSAGES").isEmpty()) {
            QSKIP("this computer has no locale to translate in");
        }
        const auto english = qScopeGuard([before = KLocalizedString::languages()] {
            KLocalizedString::setLanguages(before);
        });
        KLocalizedString::addDomainLocaleDir("plasma-virtual-machines", QStringLiteral(PVM_LOCALE_DIR));
        KLocalizedString::setLanguages({u"nl"_s});
        QVERIFY2(KLocalizedString::isApplicationTranslatedInto(u"nl"_s), PVM_LOCALE_DIR);

        QStringList problems;
        // What is cut off at the size that a window has by itself.
        const auto look = [&problems](const QWidget &window, const QString &place) {
            const QList<QWidget *> widgets = window.findChildren<QWidget *>();
            for (const QWidget *widget : widgets) {
                const auto *label = qobject_cast<const QLabel *>(widget);
                const auto *button = qobject_cast<const QAbstractButton *>(widget);
                const auto *box = qobject_cast<const QComboBox *>(widget);
                if (const auto *number = qobject_cast<const QAbstractSpinBox *>(widget); number != nullptr && number->isVisible()) {
                    const auto *field = number->findChild<const QLineEdit *>();
                    const int needed = field->fontMetrics().horizontalAdvance(number->text()) + 2;
                    if (needed > field->width()) {
                        problems.append(u"%1: \"%2\" in a number field needs %3 and has %4"_s.arg(place, number->text()).arg(needed).arg(field->width()));
                    }
                }
                const bool isText = (label != nullptr && !label->wordWrap() && !label->text().isEmpty()) || (button != nullptr && !button->text().isEmpty())
                    || (box != nullptr && !box->isEditable());
                // The title of the page is there without being drawn, because the list next to it has the same.
                const bool isTitle = widget->parentWidget() != nullptr && widget->parentWidget()->parentWidget() != nullptr
                    && (widget->parentWidget()->inherits("KTitleWidget") || widget->parentWidget()->parentWidget()->inherits("KTitleWidget"));
                if (!isText || isTitle || !widget->isVisible() || widget->sizeHint().width() <= widget->width() + 1) {
                    continue;
                }
                const QString text = label != nullptr ? label->text() : button != nullptr ? button->text() : box->currentText();
                problems.append(u"%1: \"%2\" needs %3 and has %4"_s.arg(place, text).arg(widget->sizeHint().width()).arg(widget->width()));
            }
            const QSize least = window.minimumSizeHint().expandedTo(window.minimumSize());
            if (least.width() > 1024 || least.height() > 700) {
                problems.append(u"%1 is too large: %2 x %3"_s.arg(place).arg(least.width()).arg(least.height()));
            }
        };
        const auto lookAtPages = [&look](KPageDialog &dialog, const QString &place) {
            const auto *model = qobject_cast<KPageWidgetModel *>(dialog.findChild<KPageWidget *>()->model());
            for (int row = 0; row < model->rowCount(); ++row) {
                dialog.setCurrentPage(model->item(model->index(row, 0)));
                QCoreApplication::processEvents();
                look(dialog, place + u'-' + QString::number(row));
                picture(dialog, u"dutch-"_s + place + u'-' + QString::number(row));
            }
        };
        SettingsDialog settings(known(*folder), false, {});
        settings.show();
        lookAtPages(settings, u"settings"_s);
        NewVmWizard wizard;
        wizard.show();
        lookAtPages(wizard, u"wizard"_s);

        VmMonitor monitor([] {
            VmSnapshot snapshot;
            snapshot.entries.append(invented(u"one"_s, VmState::Running));
            return snapshot;
        });
        MainWindow window(&monitor);
        monitor.start();
        QTRY_VERIFY(monitor.isLoaded());
        QCOMPARE(window.actionCollection()->action(u"vm_new"_s)->text().remove(u'&'), u"Nieuw…"_s);
        const QList<QAction *> menus = window.menuBar()->actions();
        QVERIFY(std::ranges::any_of(menus, [](const QAction *menu) {
            return menu->text().remove(u'&') == "Virtuele machine"_L1;
        }));
        CloneDialog clone(known(*folder), {}, {});
        PhysicalDiskDialog disks({});
        SnapshotDialog snapshot(known(*folder), {}, nullptr);
        FirstStartDialog first(u"web"_s, true);
        FortiGateStartDialog fortigate(u"edge"_s, true);
        LinkQualityDialog quality(LinkQuality{}, LinkQuality{});
        HostCheckDialog host;
        ManualWindow manual;
        for (QWidget *widget : std::initializer_list<QWidget *>{&window, &clone, &disks, &snapshot, &first, &fortigate, &quality, &host, &manual}) {
            widget->show();
            QCoreApplication::processEvents();
            const QString place = QString::fromLatin1(widget->metaObject()->className()).section(u':', -1);
            look(*widget, place);
            picture(*widget, u"dutch-"_s + place);
        }
        QCOMPARE(manual.findChild<QListWidget *>(u"contents"_s)->item(0)->text(), u"Handleiding"_s);
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join(u'\n')));
    }

    // LNG-1: the Dutch pages have the same headings, commands and links as the English ones.
    void dutchManual()
    {
        const auto partsOf = [](const QString &path) {
            QFile file(path);
            QStringList parts;
            if (!file.open(QIODevice::ReadOnly)) {
                return parts;
            }
            const QString text = QString::fromUtf8(file.readAll());
            static const QRegularExpression part(u"^(#+) |^( {4,}\\S+ \\S+)|\\]\\(([^)]*)\\)|^\\|"_s, QRegularExpression::MultilineOption);
            for (auto matches = part.globalMatch(text); matches.hasNext();) {
                const QRegularExpressionMatch match = matches.next();
                parts.append(match.captured(match.lastCapturedIndex()).trimmed());
            }
            return parts;
        };
        const QStringList pages = ManualWindow::pages();
        for (const QString &page : pages) {
            const QStringList original = partsOf(u":/manual/"_s + page + u".md"_s);
            QVERIFY2(!original.isEmpty(), qPrintable(page));
            QVERIFY2(partsOf(u":/manual/nl/"_s + page + u".md"_s) == original, qPrintable(page));
        }
    }

    // DOC-1.
    void manual()
    {
        ManualWindow window;
        window.show();
        auto *contents = window.findChild<QListWidget *>(u"contents"_s);
        auto *text = window.findChild<QTextBrowser *>(u"page"_s);
        const QStringList pages = ManualWindow::pages();
        QCOMPARE(QDir(u":/manual"_s).entryList(QDir::Files).size(), pages.size());
        QCOMPARE(contents->count(), pages.size());
        for (int i = 0; i < contents->count(); ++i) {
            contents->setCurrentRow(i);
            QVERIFY2(!contents->item(i)->text().isEmpty() && text->toPlainText().startsWith(contents->item(i)->text()), qPrintable(pages.at(i)));
            // Every link goes to a page that is there.
            for (QTextBlock block = text->document()->begin(); block.isValid(); block = block.next()) {
                for (auto part = block.begin(); !part.atEnd(); ++part) {
                    const QString link = part.fragment().charFormat().anchorHref();
                    QVERIFY2(link.isEmpty() || pages.contains(link.chopped(3)), qPrintable(link));
                }
            }
        }
        window.showPage(u"windows"_s);
        QCOMPARE(contents->currentItem()->text(), u"Microsoft Windows"_s);
        QCoreApplication::processEvents();
        picture(window, u"manual"_s);
        Q_EMIT text->anchorClicked(QUrl(u"networks.md"_s));
        QCOMPARE(contents->currentItem()->text(), u"Networks"_s);
    }

    // POL-2, POL-4: every field has a name and the keyboard reaches it, and all fits in a small window.
    void fieldsHaveNames()
    {
        const Result<QString> folder = makeVm(u"names"_s);
        QVERIFY(folder.has_value());
        const auto check = [](QWidget &window) {
            QStringList problems;
            const QList<QWidget *> widgets = window.findChildren<QWidget *>();
            for (QWidget *widget : widgets) {
                const bool isField = qobject_cast<QAbstractButton *>(widget) != nullptr || qobject_cast<QLineEdit *>(widget) != nullptr
                    || qobject_cast<QComboBox *>(widget) != nullptr || qobject_cast<QAbstractSpinBox *>(widget) != nullptr
                    || qobject_cast<QAbstractItemView *>(widget) != nullptr || qobject_cast<QPlainTextEdit *>(widget) != nullptr;
                // The parts of a field, and what belongs to Qt or KDE, are not looked at.
                const QWidget *parent = widget->parentWidget();
                const bool isPart = qobject_cast<const QComboBox *>(parent) != nullptr || qobject_cast<const QAbstractSpinBox *>(parent) != nullptr
                    || qobject_cast<const QLineEdit *>(parent) != nullptr || widget->window() != &window || widget->objectName().startsWith("qt_"_L1)
                    || parent->inherits("KPageWidget") || parent->inherits("KMessageWidget") || widget->inherits("QHeaderView");
                const bool isUnused = parent->objectName() == "KPageView::Search"_L1 && !widget->isVisibleTo(&window);
                if (!isField || isPart || isUnused) {
                    continue;
                }
                const QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(widget);
                const QString id = QLatin1StringView(widget->metaObject()->className()) + u' ' + widget->objectName() + u" in "_s
                    + QLatin1StringView(parent->metaObject()->className()) + u' ' + parent->objectName();
                if (accessible == nullptr || accessible->text(QAccessible::Name).isEmpty()) {
                    problems.append(u"no name: "_s + id);
                }
                if ((widget->focusPolicy() & Qt::TabFocus) == 0 && !widget->inherits("QToolButton")) {
                    problems.append(u"no keyboard: "_s + id);
                }
            }
            return problems;
        };
        SettingsDialog settings(known(*folder), false, {});
        settings.show();
        visitPages(settings);
        NewVmWizard wizard;
        wizard.show();
        PhysicalDiskDialog disks({});
        SnapshotDialog snapshot(known(*folder), {}, nullptr);
        VmMonitor monitor([] {
            return VmSnapshot();
        });
        MainWindow window(&monitor);
        QStringList problems;
        for (QWidget *widget : {static_cast<QWidget *>(&settings),
                                static_cast<QWidget *>(&wizard),
                                static_cast<QWidget *>(&disks),
                                static_cast<QWidget *>(&snapshot),
                                static_cast<QWidget *>(&window)}) {
            problems += check(*widget);
            const QSize least = widget->minimumSizeHint().expandedTo(widget->minimumSize());
            if (least.width() > 1024 || least.height() > 700) {
                problems.append(u"too large: %1 %2 x %3"_s.arg(QLatin1StringView(widget->metaObject()->className())).arg(least.width()).arg(least.height()));
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join(u'\n')));
    }

    // WIN-1: changes made elsewhere are noticed, and nothing is read again without a reason.
    void monitorFollowsChanges()
    {
        std::atomic_int loads = 0;
        VmMonitor monitor([&loads] {
            ++loads;
            return VmMonitor::readAll();
        });
        monitor.start();
        QTRY_VERIFY(monitor.isLoaded());
        QCOMPARE(monitor.snapshot().entries.size(), 0);

        const Result<QString> folder = makeVm(u"seen"_s);
        QVERIFY2(folder.has_value(), qPrintable(folder ? QString() : folder.error().fullText()));
        QTRY_COMPARE(monitor.snapshot().entries.size(), 1);
        QVERIFY(monitor.snapshot().entries.constFirst().state() == VmState::Stopped);
        QVERIFY(monitor.find(*folder) != nullptr);

        // Twice, because saving replaces the file that is watched.
        for (const QString &text : {u"first"_s, u"second"_s}) {
            Result<VmConfig> config = VmStore::load(*folder);
            QVERIFY(config.has_value());
            config->description = text;
            QVERIFY(VmStore::save(*folder, *config).has_value());
            QTRY_COMPARE(monitor.snapshot().entries.constFirst().vm.config->description, text);
        }
        QTest::qWait(500);
        const int quiet = loads;
        QTest::qWait(1500);
        QCOMPARE(loads.load(), quiet);

        QVERIFY(QDir(*folder).removeRecursively());
        QTRY_COMPARE(monitor.snapshot().entries.size(), 0);
    }

    // WIN-3, WIN-6: what cannot be undone asks first, and a refused start explains itself.
    void startErrorAndDelete()
    {
        const Result<QString> folder = makeVm(u"doomed"_s);
        QVERIFY(folder.has_value());
        QVERIFY(QFile::remove(*folder + u"/disks/disk0.qcow2"_s));
        VmMonitor monitor;
        MainWindow window(&monitor);
        window.show();
        monitor.start();
        QTRY_COMPARE(window.selectedFolder(), *folder);
        window.actionCollection()->action(u"vm_start"_s)->trigger();
        // Not twice while it is busy.
        QVERIFY(!window.actionCollection()->action(u"vm_start"_s)->isEnabled());
        auto *error = waitForDialog<KMessageDialog>();
        QVERIFY(error != nullptr);
        const QList<QLabel *> labels = error->findChildren<QLabel *>();
        QVERIFY(std::ranges::any_of(labels, [](const QLabel *label) {
            return label->text().contains(u"disk0"_s);
        }));
        picture(*error, u"start-error"_s);
        error->close();
        QTRY_VERIFY(window.actionCollection()->action(u"vm_delete"_s)->isEnabled());

        for (const bool agree : {false, true}) {
            window.actionCollection()->action(u"vm_delete"_s)->trigger();
            auto *question = waitForDialog<KMessageDialog>();
            QVERIFY(question != nullptr);
            QPushButton *button = buttonWithText(question, agree ? u"Delete"_s : u"Cancel"_s);
            QVERIFY(button != nullptr);
            button->click();
            QTRY_VERIFY(waitForDialogGone());
            if (!agree) {
                QTest::qWait(300);
                QVERIFY(QFile::exists(VmStore::configPath(*folder)));
            }
        }
        QTRY_VERIFY(!QFile::exists(*folder));
        QTRY_VERIFY(window.selectedFolder().isEmpty());
        window.close();
    }

    void renameKeepsTheSelection()
    {
        QVERIFY(makeVm(u"another"_s).has_value());
        QVERIFY(makeVm(u"before"_s).has_value());
        VmMonitor monitor;
        MainWindow window(&monitor);
        window.show();
        window.selectVm(QDir::homePath() + u"/VM/before"_s);
        monitor.start();
        QTRY_VERIFY(window.selectedFolder().endsWith(u"/before"_s));
        window.actionCollection()->action(u"vm_rename"_s)->trigger();
        auto *dialog = waitForDialog<QInputDialog>();
        QVERIFY(dialog != nullptr);
        dialog->setTextValue(u"zebra"_s);
        dialog->accept();
        QTRY_VERIFY(window.selectedFolder().endsWith(u"/zebra"_s));
        window.close();
    }

    // OS-5: maker, product and version, and what is not in the lists.
    void systemInThreeSteps()
    {
        const auto entry = [](const QString &id, const QString &name, const QString &distro, OsFamily family, int year = 2000) {
            OsEntry result;
            result.id = id;
            result.name = name;
            result.distro = distro;
            result.family = family;
            result.released = QDate(year, 1, 1);
            return result;
        };
        OsSelector selector;
        QSignalSpy changed(&selector, &OsSelector::currentChanged);
        auto *maker = selector.findChild<QComboBox *>(u"maker"_s);
        auto *product = selector.findChild<QComboBox *>(u"product"_s);
        auto *version = selector.findChild<QComboBox *>(u"version"_s);
        // Chosen before the lists are there, as in the settings of a machine.
        selector.setCurrentId(u"debian13"_s);
        QVERIFY(selector.currentEntry() == nullptr);
        selector.setEntries(QList<OsEntry>{entry(u"debian12"_s, u"Debian 12"_s, u"debian"_s, OsFamily::Linux),
                                           entry(u"debian13"_s, u"Debian 13"_s, u"debian"_s, OsFamily::Linux),
                                           entry(u"arch"_s, u"Arch Linux"_s, u"archlinux"_s, OsFamily::Linux),
                                           entry(u"win11"_s, u"Microsoft Windows 11"_s, u"win"_s, OsFamily::Windows, 2021),
                                           entry(u"win2k25"_s, u"Microsoft Windows Server 2025"_s, u"win"_s, OsFamily::Windows, 2024)}
                            + OsList::builtIn());
        QCOMPARE(changed.size(), 1);
        QCOMPARE(maker->currentText(), u"Linux"_s);
        QCOMPARE(product->currentText(), u"Debian"_s);
        QCOMPARE(version->currentText(), u"13"_s);
        QCOMPARE(selector.currentEntry()->name, u"Debian 13"_s);
        picture(selector, u"system"_s);

        maker->setCurrentIndex(maker->findText(u"Microsoft"_s));
        QCOMPARE(product->currentText(), u"Microsoft Windows"_s);
        QCOMPARE(selector.currentId(), u"win11"_s);
        product->setCurrentIndex(product->findText(u"Microsoft Windows Server"_s));
        QCOMPARE(selector.currentId(), u"win2k25"_s);
        maker->setCurrentIndex(maker->findText(u"Linux"_s));
        QCOMPARE(selector.currentId(), u"linux"_s);
        QVERIFY(version->isHidden());
        product->setCurrentIndex(product->findText(u"Arch Linux"_s));
        QVERIFY(version->isHidden());
        product->setCurrentIndex(product->findText(u"Debian"_s));
        QVERIFY(!version->isHidden());
        QCOMPARE(selector.currentId(), u"debian13"_s);
        version->setCurrentIndex(1);
        QCOMPARE(selector.currentId(), u"debian12"_s);
        QCOMPARE(changed.size(), 7);

        // OS-7: Windows 1.0 to 3.11 is not offered, but a machine that has it keeps it.
        selector.setEntries({entry(u"msdos6.22"_s, u"Microsoft MS-DOS 6.22"_s, u"msdos"_s, OsFamily::Windows),
                             entry(u"win3.1"_s, u"Microsoft Windows 3.1"_s, u"win"_s, OsFamily::Windows)});
        maker->setCurrentIndex(maker->findText(u"Microsoft"_s));
        QCOMPARE(product->count(), 1);
        QVERIFY(product->currentText().startsWith(u"MS-DOS"_s));
        selector.setCurrentId(u"win3.1"_s);
        QCOMPARE(product->currentText(), u"Microsoft Windows"_s);
        QCOMPARE(version->currentText(), u"3.1"_s);

        selector.setCurrentId(u"plan9"_s);
        QCOMPARE(maker->currentText(), u"Other"_s);
        QCOMPARE(product->currentText(), u"plan9"_s);
        QCOMPARE(selector.currentId(), u"plan9"_s);
        selector.setCurrentId({});
        QCOMPARE(maker->currentIndex(), -1);
        QVERIFY(!product->isEnabled());
        QVERIFY(selector.currentId().isEmpty());
    }

    // Qt keeps the highlight on an item that was only pointed at.
    void listsOpenAtTheChosenItem()
    {
        DropDown list;
        list.addItems({u"one"_s, u"two"_s, u"three"_s});
        list.setCurrentIndex(1);
        list.show();
        for (int round = 0; round < 2; ++round) {
            list.showPopup();
            QCOMPARE(list.view()->currentIndex().row(), 1);
            QWidget *viewport = list.view()->viewport();
            const QPoint first = list.view()->visualRect(list.model()->index(0, 0)).center();
            QMouseEvent move(QEvent::MouseMove, first, viewport->mapToGlobal(first), Qt::NoButton, Qt::NoButton, {});
            QApplication::sendEvent(viewport, &move);
            QCOMPARE(list.view()->currentIndex().row(), 0);
            list.hidePopup();
            QTRY_VERIFY(!list.view()->isVisible());
            QCOMPARE(list.currentIndex(), 1);
        }
        list.setCurrentIndex(-1);
        list.showPopup();
        QVERIFY(!list.view()->currentIndex().isValid());
        list.hidePopup();
    }

    void sizesHaveUnits()
    {
        using Unit = SizeEdit::Unit;
        SizeEdit size({Unit::MiB, Unit::GiB, Unit::TiB}, MiB, 64 * 1024 * 1024 * MiB);
        QSignalSpy changed(&size, &SizeEdit::bytesChanged);
        auto *number = size.findChild<QDoubleSpinBox *>();
        auto *unit = size.findChild<QComboBox *>();
        const auto shows = [number, unit](double value, const QString &name) {
            return qFuzzyCompare(number->value(), value) && unit->currentText() == name;
        };
        size.setBytes(20 * 1024 * MiB);
        QVERIFY(shows(20, u"GiB"_s));
        QCOMPARE(number->text(), u"20"_s);
        size.setBytes(1536 * MiB);
        QVERIFY(shows(1.5, u"GiB"_s));
        QCOMPARE(number->text(), QLocale().toString(1.5));
        size.setBytes(777 * MiB);
        QVERIFY(shows(777, u"MiB"_s));
        size.setBytes(2 * 1024 * 1024 * MiB);
        QVERIFY(shows(2, u"TiB"_s));
        // Another unit keeps the number.
        unit->setCurrentText(u"GiB"_s);
        QVERIFY(shows(2, u"GiB"_s));
        QCOMPARE(size.bytes(), 2 * 1024 * MiB);
        QCOMPARE(changed.size(), 5);
        QTest::keyClick(number, Qt::Key_Return);
        QCOMPARE(changed.size(), 5);
        number->setValue(0.5);
        QCOMPARE(size.bytes(), 512 * MiB);
        // Out of range in the new unit.
        number->setValue(5000);
        unit->setCurrentText(u"TiB"_s);
        QVERIFY(shows(64, u"TiB"_s));
        QCOMPARE(size.bytes(), 64 * 1024 * 1024 * MiB);
        size.setBytes(0);
        QCOMPARE(size.bytes(), MiB);
        // What the file says is not rounded by showing it.
        size.setBytes(5 * MiB + 1);
        QCOMPARE(size.bytes(), 5 * MiB + 1);
    }

    /// UNA-1 to UNA-3.
    void wizardInstallsWindows()
    {
        using namespace InventedMedia;
        const auto write = [](const QString &path, const QByteArray &data) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
        };
        const QString iso = QDir::homePath() + u"/windows.iso"_s;
        const QString other = QDir::homePath() + u"/other.iso"_s;
        QVERIFY(write(
            iso,
            InventedMedia::iso(wim(description(image(u"Windows 11 Home"_s, u"Windows 11 Home"_s, 26100) + image(u"Windows 11 Pro"_s, u"Windows 11 Pro"_s, 26100)
                                               + image(u"Windows 7"_s, u"Windows 7"_s, 7601))))));
        QVERIFY(write(other, QByteArray(100000, 'x')));
        NewVmWizard wizard;
        wizard.show();
        // A page gets its parent when it is shown for the first time.
        visitPages(wizard);
        auto *source = wizard.findChild<KUrlRequester *>(u"file"_s);
        auto *system = wizard.findChild<OsSelector *>(u"system"_s);
        const auto isValid = [&wizard] {
            return wizard.isValid(wizard.currentPage());
        };
        const auto toSystem = [&] {
            while (wizard.currentPage()->header() != u"Which system will run in it, and what is it called?"_s) {
                wizard.next();
            }
        };
        source->setText(iso);
        QTRY_VERIFY_WITH_TIMEOUT(isValid(), 60000);
        QTRY_VERIFY_WITH_TIMEOUT(system->isEnabled(), 60000);
        toSystem();
        system->setCurrentId(u"win11"_s);
        wizard.findChild<QLineEdit *>(u"name"_s)->setText(u"my-windows_11"_s);
        QTRY_VERIFY(isValid());
        wizard.next();
        auto *edit = wizard.findChild<UnattendedEdit *>();
        QVERIFY(edit != nullptr);

        // By hand unless the user wants otherwise.
        QVERIFY(edit->isVisible() && isValid() && !wizard.request().answers);
        auto *edition = edit->findChild<QComboBox *>(u"edition"_s);
        QVERIFY(!edition->isVisible());
        edit->findChild<QCheckBox *>(u"unattended"_s)->click();
        QVERIFY(edition->isVisible() && !isValid());
        // Windows 7 is too old for it.
        QCOMPARE(edition->count(), 2);
        edition->setCurrentIndex(1);
        QCOMPARE(edit->findChild<QLineEdit *>(u"computername"_s)->text(), u"my-windows-11"_s);
        for (const QString &list : {u"keyboard"_s, u"region"_s, u"timezone"_s}) {
            QVERIFY2(edit->findChild<QComboBox *>(list)->currentIndex() >= 0, qPrintable(list));
        }
        edit->findChild<QLineEdit *>(u"username"_s)->setText(u"tester"_s);
        auto *password = edit->findChild<KPasswordLineEdit *>(u"accountpassword"_s);
        auto *again = edit->findChild<KPasswordLineEdit *>(u"accountpasswordagain"_s);
        password->setPassword(u"Invented-7"_s);
        QVERIFY(!isValid());
        again->setPassword(u"Other"_s);
        QVERIFY(!isValid() && !edit->findChild<KMessageWidget *>(u"unattendedproblem"_s)->isHidden());
        again->setPassword(u"Invented-7"_s);
        QTRY_VERIFY(isValid());
        // The text takes no more space than its lines need.
        const auto *note = edit->findChild<QLabel *>(u"accountnote"_s);
        const auto rowHeight = [edit, note] {
            // From the field above it to the one below it, which has a heading in between.
            const int above = edit->findChild<QWidget *>(u"accountpasswordagain"_s)->mapTo(edit, QPoint(0, 0)).y();
            const int below = edit->findChild<QWidget *>(u"keyboard"_s)->mapTo(edit, QPoint(0, 0)).y();
            return below - above - note->heightForWidth(note->width());
        };
        QTRY_VERIFY2(rowHeight() < 110, qPrintable(QString::number(rowHeight())));
        picture(wizard, u"wizard-unattended"_s);
        // Also after the page was drawn, which is when Qt lays out what was not visible before.
        QTest::qWait(100);
        QVERIFY2(rowHeight() < 110, qPrintable(QString::number(rowHeight())));
        QVERIFY(note->mapTo(edit, QPoint(0, note->height())).y() <= edit->findChild<QWidget *>(u"keyboard"_s)->mapTo(edit, QPoint(0, 0)).y());
        picture(wizard, u"wizard-unattended-later"_s);
        const auto *problem = edit->findChild<KMessageWidget *>(u"unattendedproblem"_s);
        QVERIFY(problem->isHidden());
        edit->findChild<QLineEdit *>(u"productkey"_s)->setText(u"12345"_s);
        QVERIFY(!isValid() && !problem->isHidden());
        edit->findChild<QLineEdit *>(u"productkey"_s)->clear();
        QVERIFY(isValid());
        const std::optional<WindowsAnswers> answers = wizard.request().answers;
        QVERIFY(answers.has_value());
        QCOMPARE(answers->edition.name, u"Windows 11 Pro"_s);
        QCOMPARE(answers->password, u"Invented-7"_s);

        // Another ISO file has nothing to install by itself, and the page goes.
        source->setText(other);
        QTRY_VERIFY(!wizard.request().answers.has_value() && !edit->hasEditions());
    }

    // WIZ-1 to WIZ-4
    void wizardCreates()
    {
        QVERIFY(makeVm(u"taken"_s).has_value());
        const QString iso = QDir::homePath() + u"/some.iso"_s;
        QFile file(iso);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QByteArray(100000, 'x'));
        file.close();

        NewVmWizard wizard;
        QSignalSpy created(&wizard, &NewVmWizard::created);
        wizard.show();
        QVERIFY(qobject_cast<QLineEdit *>(wizard.focusWidget()) != nullptr);
        visitPages(wizard);
        const auto isValid = [&wizard] {
            return wizard.isValid(wizard.currentPage());
        };
        const auto shown = [&wizard](const QString &name) {
            const auto *message = wizard.findChild<KMessageWidget *>(name);
            return message->isHidden() ? QString() : message->text();
        };
        QVERIFY(!isValid());
        QVERIFY(!shown(u"sourcemessage"_s).isEmpty());
        auto *source = wizard.findChild<KUrlRequester *>(u"file"_s);
        source->setText(QDir::homePath() + u"/missing.iso"_s);
        QTRY_VERIFY(shown(u"sourcemessage"_s).contains(u"does not exist"_s));
        QVERIFY(!isValid());
        source->setText(iso);
        // Waits for the database of operating systems, which is slow under the sanitizers.
        QTRY_VERIFY_WITH_TIMEOUT(isValid(), 60000);
        QVERIFY(shown(u"sourcemessage"_s).contains(u"not recognised"_s));
        picture(wizard, u"wizard-source"_s);
        wizard.next();

        auto *system = wizard.findChild<OsSelector *>(u"system"_s);
        QTRY_VERIFY_WITH_TIMEOUT(system->isEnabled(), 60000);
        system->setCurrentId(u"linux"_s);
        auto *name = wizard.findChild<QLineEdit *>(u"name"_s);
        // Names of virtual machines have no spaces, so the short name is proposed.
        QCOMPARE(name->text(), u"linux"_s);
        QTRY_VERIFY(isValid());
        name->setText(u"TAKEN"_s);
        QVERIFY(!isValid());
        QTRY_VERIFY(!shown(u"namemessage"_s).isEmpty());
        QVERIFY(!isValid());
        picture(wizard, u"wizard-name"_s);
        name->setText(u"fresh"_s);
        QTRY_VERIFY(isValid());
        // Another system does not replace a name the user chose.
        system->setCurrentId(u"windows"_s);
        QCOMPARE(name->text(), u"fresh"_s);
        system->setCurrentId({});
        QTest::qWait(300);
        QVERIFY(!isValid());
        system->setCurrentId(u"bsd"_s);
        QTRY_VERIFY(isValid());
        wizard.next();

        // Enter in a number that did not change goes to the next page.
        QTRY_VERIFY(isValid());
        const KPageWidgetItem *hardware = wizard.currentPage();
        QTest::keyClick(wizard.findChild<SizeEdit *>(u"memory"_s)->findChild<QDoubleSpinBox *>(), Qt::Key_Return);
        QVERIFY(wizard.currentPage() != hardware);
        wizard.back();
        QCOMPARE(wizard.currentPage(), hardware);
        wizard.findChild<SizeEdit *>(u"memory"_s)->setBytes(300 * MiB);
        wizard.findChild<SizeEdit *>(u"disksize"_s)->setBytes(512 * MiB);
        QTRY_VERIFY(isValid());
        // WIZ-12: the number fields of a page have one width.
        const auto *processors = wizard.findChild<QSpinBox *>(u"cores"_s);
        const auto placeOf = [&wizard](const QWidget *widget) {
            return QRect(widget->mapTo(&wizard, QPoint()), widget->size());
        };
        for (const QString &field : {u"memory"_s, u"disksize"_s}) {
            const QRect number = placeOf(wizard.findChild<SizeEdit *>(field)->findChild<QDoubleSpinBox *>());
            QCOMPARE(number.left(), placeOf(processors).left());
            QCOMPARE(number.width(), processors->width());
        }
        picture(wizard, u"wizard-hardware"_s);
        // STO-11, STO-17: the page waits for a password that was typed twice.
        auto *encryption = wizard.findChild<EncryptionEdit *>();
        encryption->findChild<QCheckBox *>(u"encrypt"_s)->click();
        QTest::qWait(300);
        QVERIFY(!isValid());
        QVERIFY(encryption->findChild<QLabel *>(u"encryptnote"_s)->isVisible());
        const QList<QLineEdit *> fields = encryption->findChildren<QLineEdit *>();
        QVERIFY(fields.size() >= 2);
        fields.at(0)->setText(DiskPassword);
        QTest::qWait(300);
        QVERIFY(!isValid());
        fields.at(1)->setText(DiskPassword);
        QTRY_VERIFY(isValid());
        QCoreApplication::processEvents();
        picture(wizard, u"wizard-encryption"_s);
        wizard.next();
        QTRY_VERIFY(isValid());
        picture(wizard, u"wizard-devices"_s);
        // All lists have one width, in which every choice fits.
        const int listWidth = wizard.findChild<QComboBox *>(u"linkkind"_s)->width();
        for (const QString &list : {u"chipset"_s, u"firmware"_s, u"diskbus"_s, u"nicmodel"_s, u"video"_s, u"sound"_s}) {
            QCOMPARE(wizard.findChild<QComboBox *>(list)->width(), listWidth);
            QVERIFY(wizard.findChild<QComboBox *>(list)->sizeHint().width() <= listWidth);
        }
        // NET-13, NET-15: the page cannot be left without a name that is possible.
        auto *kind = wizard.findChild<QComboBox *>(u"linkkind"_s);
        kind->setCurrentIndex(kind->findData(static_cast<int>(NicBackend::Bridge)));
        auto *bridge = wizard.findChild<QComboBox *>(u"linkbridge"_s);
        bridge->setEditText(u"not a bridge"_s);
        QTRY_VERIFY(shown(u"devicesmessage"_s).contains(u"cannot be the name of a bridge"_s));
        QVERIFY(!isValid());
        bridge->setEditText({});
        QTRY_VERIFY(shown(u"devicesmessage"_s).contains(u"Give the name"_s));
        kind->setCurrentIndex(kind->findData(static_cast<int>(NicBackend::Internal)));
        QTRY_VERIFY(isValid());
        QCoreApplication::processEvents();
        picture(wizard, u"wizard-network"_s);
        wizard.next();
        const auto *summary = wizard.findChild<QFormLayout *>(u"summary"_s);
        QCOMPARE(qobject_cast<QLabel *>(summary->itemAt(0, QFormLayout::FieldRole)->widget())->text(), u"fresh"_s);
        QTRY_VERIFY(summary->itemAt(0, QFormLayout::FieldRole)->widget()->isVisible());
        for (int row = 0; row < summary->rowCount(); ++row) {
            const QWidget *value = summary->itemAt(row, QFormLayout::FieldRole)->widget();
            QVERIFY(value->width() > wizard.width() / 2);
            QVERIFY(value->height() >= value->heightForWidth(value->width()));
        }
        picture(wizard, u"wizard-summary"_s);
        const QString folder = QDir::homePath() + u"/VM/fresh"_s;
        QVERIFY(!QFile::exists(folder));
        wizard.findChild<QCheckBox *>(u"start"_s)->setChecked(false);
        wizard.accept();
        QTRY_COMPARE_WITH_TIMEOUT(created.size(), 1, 60000);
        QCOMPARE(created.at(0).at(0).toString(), folder);
        QCOMPARE(created.at(0).at(1).toBool(), false);
        QVERIFY(!wizard.isVisible());
        const Result<VmConfig> config = VmStore::load(folder);
        QVERIFY(config.has_value());
        QCOMPARE(config->os, u"bsd"_s);
        QVERIFY(config->disks.at(0).encrypted);
        {
            const DiskKey::Scope key(DiskPassword);
            QVERIFY(EncryptedDisks::check(folder, *config).has_value());
        }
        QCOMPARE(config->memory.sizeMiB, 300);
        QCOMPARE(VmManager::linkOf(config->nics.at(0)), (VmManager::NicLink{NicBackend::Internal, {}, u"internal"_s, {}}));
        QCOMPARE(config->cdroms.size(), 1);
        QCOMPARE(config->cdroms.constFirst().file, iso);
        QVERIFY(config->input.tablet);
        QCOMPARE(Allocator::bootOrder(*config), (QStringList{u"disk0"_s, u"cd0"_s}));
    }

    // IMP-2: content that is not recognised is only used after the user confirms it.
    // WIZ-7 to WIZ-10, HW-5: the lists follow the system, except where the user chose.
    void wizardProposesHardware()
    {
        TestSupport::writeFirmware(QDir::homePath() + u"/fw"_s);
        qputenv("PLASMA_VM_FIRMWARE_DIRS", (QDir::homePath() + u"/fw/system"_s).toUtf8());
        const auto restore = qScopeGuard([] {
            qunsetenv("PLASMA_VM_FIRMWARE_DIRS");
        });
        const QString drivers = QDir::homePath() + u"/virtio-win.iso"_s;
        TestSupport::writeTestFile(drivers, "iso");

        NewVmWizard wizard;
        wizard.show();
        visitPages(wizard);
        wizard.findChild<QRadioButton *>(u"empty"_s)->setChecked(true);
        auto *system = wizard.findChild<OsSelector *>(u"system"_s);
        QTRY_VERIFY_WITH_TIMEOUT(system->isEnabled(), 60000);
        wizard.next();
        const auto list = [&wizard](const QString &name) {
            return wizard.findChild<QComboBox *>(name);
        };
        const auto box = [&wizard](const QString &name) {
            return wizard.findChild<QCheckBox *>(name);
        };
        const auto choose = [&list](const QString &name, auto choice) {
            const int index = list(name)->findData(static_cast<int>(choice));
            QVERIFY(index >= 0);
            list(name)->setCurrentIndex(index);
        };
        const auto shown = [&wizard](const QString &name) {
            const auto *message = wizard.findChild<KMessageWidget *>(name);
            return message->isHidden() ? QString() : message->text();
        };
        const auto hardware = [&wizard] {
            return wizard.request().options.hardware;
        };
        auto *file = wizard.findChild<KUrlRequester *>(u"driversfile"_s);

        // Windows 11 without a CD with drivers: hardware it knows itself.
        system->setCurrentId(u"win11"_s);
        QVERIFY(system->currentEntry() != nullptr);
        QCOMPARE(hardware(), Profiles::hardware(u"win11"_s, false));
        QVERIFY(box(u"driverscd"_s)->isChecked());
        QVERIFY(!box(u"driverscd"_s)->isHidden());
        QVERIFY(!wizard.request().driversIso);
        QVERIFY(list(u"diskbus"_s)->currentText().contains(u"SATA"_s));

        // HW-4: the processor model is a choice of its own, which another system leaves alone.
        QVERIFY(list(u"cpumodel"_s)->currentText().contains(u"recommended"_s));
        choose(u"cpumodel"_s, CpuModel::SkylakeClient);
        QVERIFY(hardware().cpu == CpuModel::SkylakeClient);
        system->setCurrentId(u"win10"_s);
        QVERIFY(hardware().cpu == CpuModel::SkylakeClient);
        choose(u"cpumodel"_s, CpuModel::Host);
        system->setCurrentId(u"win11"_s);
        QVERIFY(list(u"diskbus"_s)->currentText().contains(u"recommended"_s));
        QTRY_VERIFY(shown(u"devicesnote"_s).contains(u"slower"_s));
        QVERIFY(!shown(u"devicesmessage"_s).contains(u"VirtIO"_s));
        // A VirtIO disk without it is possible, with a warning.
        choose(u"diskbus"_s, DiskBus::VirtioScsi);
        QTRY_VERIFY(shown(u"devicesmessage"_s).contains(u"shows no disk"_s));
        // An emulated SCSI card that the firmware cannot start from is possible too, with a warning.
        choose(u"diskbus"_s, DiskBus::Pvscsi);
        QTRY_VERIFY(shown(u"devicesmessage"_s).contains(u"VMware PVSCSI"_s));
        choose(u"diskbus"_s, DiskBus::Sata);
        QTRY_VERIFY(!shown(u"devicesmessage"_s).contains(u"VMware PVSCSI"_s));

        // A system the user has not chosen anything for yet, then with the CD.
        NewVmWizard second;
        second.show();
        visitPages(second);
        second.findChild<QRadioButton *>(u"empty"_s)->setChecked(true);
        auto *secondSystem = second.findChild<OsSelector *>(u"system"_s);
        QTRY_VERIFY_WITH_TIMEOUT(secondSystem->isEnabled(), 60000);
        secondSystem->setCurrentId(u"win11"_s);
        second.findChild<KUrlRequester *>(u"driversfile"_s)->setText(drivers);
        QCOMPARE(second.request().options.hardware, Profiles::hardware(u"win11"_s, true));
        QCOMPARE(second.request().driversIso.value_or(QString()), drivers);
        const auto *note = second.findChild<KMessageWidget *>(u"devicesnote"_s);
        QTRY_VERIFY(note->text().contains(u"vioscsi"_s));
        QVERIFY(note->text().contains(u"w11"_s));
        for (int page = 0; page < 3; ++page) {
            QTRY_VERIFY(second.isValid(second.currentPage()));
            second.next();
        }
        QTRY_VERIFY(second.isValid(second.currentPage()));
        picture(second, u"wizard-devices-windows11"_s);
        second.findChild<QCheckBox *>(u"driverscd"_s)->setChecked(false);
        QCOMPARE(second.request().options.hardware, Profiles::hardware(u"win11"_s, false));
        QVERIFY(!second.request().driversIso);
        second.reject();

        // The older chipset: what it cannot have changes, and that is said.
        file->setText(drivers);
        choose(u"diskbus"_s, DiskBus::Nvme);
        choose(u"chipset"_s, Chipset::I440fx);
        QVERIFY(hardware().disk != DiskBus::Nvme);
        QVERIFY(!hardware().tpm && !hardware().secureBoot);
        QVERIFY(!box(u"tpm"_s)->isEnabled() && !box(u"secureboot"_s)->isEnabled());
        QCOMPARE(list(u"diskbus"_s)->findData(static_cast<int>(DiskBus::Nvme)), -1);
        QTRY_VERIFY(shown(u"devicesnote"_s).contains(u"No TPM"_s));
        choose(u"chipset"_s, Chipset::Q35);
        QVERIFY(hardware().tpm && hardware().secureBoot);
        choose(u"firmware"_s, Firmware::Bios);
        QVERIFY(!hardware().secureBoot);

        // Another system: its own defaults, except for what was chosen by hand.
        choose(u"nicmodel"_s, NicModel::Vmxnet3);
        wizard.findChild<SizeEdit *>(u"memory"_s)->setBytes(300 * MiB);
        system->setCurrentId(u"linux"_s);
        QVERIFY(box(u"driverscd"_s)->isHidden());
        QVERIFY(!wizard.request().driversIso);
        QVERIFY(hardware().nic == NicModel::Vmxnet3);
        QCOMPARE(wizard.request().options.memoryMiB, 300);
        QVERIFY(hardware().clock == ClockBase::Utc);
        QVERIFY(!hardware().hyperv);

        // Windows XP with a VirtIO disk gets a floppy drive for the driver.
        system->setCurrentId(u"winxp"_s);
        QCOMPARE(hardware().floppies, 0);
        choose(u"chipset"_s, Chipset::I440fx);
        choose(u"diskbus"_s, DiskBus::VirtioBlk);
        QCOMPARE(hardware().floppies, 1);
        QTRY_VERIFY(shown(u"devicesmessage"_s).contains(u"F6"_s));

        // No image for it on this computer: the page cannot be left.
        qputenv("PLASMA_VM_FIRMWARE_DIRS", "/nonexistent");
        choose(u"firmware"_s, Firmware::Uefi);
        QTRY_VERIFY(shown(u"devicesmessage"_s).contains(u"UEFI"_s));
        wizard.reject();
    }

    void wizardAsksAboutUnknownImages()
    {
        const QString image = QDir::homePath() + u"/plain.img"_s;
        QFile file(image);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.resize(1024 * 1024));
        file.close();
        NewVmWizard wizard;
        wizard.show();
        wizard.findChild<QRadioButton *>(u"import"_s)->setChecked(true);
        wizard.findChild<KUrlRequester *>(u"file"_s)->setText(image);
        auto *confirm = wizard.findChild<QCheckBox *>(u"confirmraw"_s);
        QTRY_VERIFY(!confirm->isHidden());
        QVERIFY(!wizard.isValid(wizard.currentPage()));
        confirm->setChecked(true);
        QVERIFY(wizard.isValid(wizard.currentPage()));
        QCOMPARE(wizard.request().disk->format, u"raw"_s);
        QVERIFY(!wizard.request().iso.has_value());
        wizard.reject();
        QVERIFY(!QFile::exists(QDir::homePath() + u"/VM"_s) || QDir(QDir::homePath() + u"/VM"_s).isEmpty());
    }

    // LOOK-4, LOOK-6: every field has a name for screen readers, and the hardware has an explanation.
    void everyFieldHasAName()
    {
        const Result<QString> folder = makeVm(u"named"_s, true);
        QVERIFY(folder.has_value());
        SettingsDialog settings(known(*folder), false, {});
        NewVmWizard wizard;
        QStringList nameless;
        for (KPageDialog *dialog : {static_cast<KPageDialog *>(&settings), static_cast<KPageDialog *>(&wizard)}) {
            dialog->show();
            visitPages(*dialog);
            int fields = 0;
            const QList<QWidget *> widgets = dialog->findChildren<QWidget *>();
            for (QWidget *widget : widgets) {
                const bool isField = qobject_cast<QComboBox *>(widget) != nullptr || qobject_cast<QAbstractSpinBox *>(widget) != nullptr
                    || qobject_cast<QAbstractButton *>(widget) != nullptr || qobject_cast<QPlainTextEdit *>(widget) != nullptr
                    || qobject_cast<QAbstractItemView *>(widget) != nullptr;
                // Without a name of their own: the parts of a larger field, such as its clear button.
                const QWidget *parent = widget->parentWidget();
                const bool isPart = widget->inherits("KUrlDragPushButton") || qobject_cast<const QLineEdit *>(parent) != nullptr
                    || (parent != nullptr && parent->inherits("QComboBoxPrivateContainer"));
                if (!isField || isPart || (widget->focusPolicy() & Qt::TabFocus) == 0) {
                    continue;
                }
                ++fields;
                const QAccessibleInterface *interface = QAccessible::queryAccessibleInterface(widget);
                QVERIFY(interface != nullptr);
                if (interface->text(QAccessible::Name).isEmpty()) {
                    nameless.append(QString::fromLatin1(widget->metaObject()->className()) + u' ' + widget->objectName() + u" in "_s
                                    + widget->parentWidget()->objectName());
                }
            }
            QVERIFY(fields > 15);
        }
        QVERIFY2(nameless.isEmpty(), qPrintable(nameless.join(u", "_s)));
        for (const QString &name : {u"chipset"_s, u"machine"_s, u"clock"_s, u"firmware"_s, u"video"_s, u"sound"_s, u"usb"_s, u"serial"_s, u"cpumodel"_s}) {
            auto *list = settings.findChild<QComboBox *>(name);
            QVERIFY2(!list->toolTip().isEmpty(), qPrintable(name));
            // Wide enough for what it shows.
            QVERIFY2(list->width() > list->fontMetrics().horizontalAdvance(list->currentText()) + 20, qPrintable(name));
        }
        wizard.reject();
    }

    // SET-1: something changed the VM just before, and the list does not know it yet.
    void settingsStartFromTheFile()
    {
        const Result<QString> folder = makeVm(u"justchanged"_s, true);
        QVERIFY(folder.has_value());
        VmEntry entry = invented(u"justchanged"_s, VmState::Stopped);
        entry.vm = known(*folder);
        VmMonitor monitor([&entry] {
            VmSnapshot snapshot;
            snapshot.entries.append(entry);
            return snapshot;
        });
        MainWindow window(&monitor);
        window.show();
        monitor.start();
        QAction *settings = window.actionCollection()->action(u"vm_settings"_s);
        QTRY_VERIFY(settings->isEnabled());

        VmConfig next = *entry.vm.config;
        next.description = u"from elsewhere"_s;
        QVERIFY(VmManager::saveSettings(*folder, *entry.vm.config, next, false).has_value());
        settings->trigger();
        auto *dialog = window.findChild<SettingsDialog *>();
        QVERIFY(dialog != nullptr);
        visitPages(*dialog);
        QCOMPARE(dialog->findChild<QPlainTextEdit *>(u"description"_s)->toPlainText(), u"from elsewhere"_s);
        QSignalSpy saved(dialog, &SettingsDialog::saved);
        dialog->findChild<SizeEdit *>(u"memory"_s)->setBytes(777 * MiB);
        dialog->accept();
        QTRY_COMPARE(saved.size(), 1);
        QCOMPARE(known(*folder).config->memory.sizeMiB, 777);
    }

    // SET-1, SET-4
    void settingsAreSaved()
    {
        const Result<QString> folder = makeVm(u"tuned"_s, true);
        QVERIFY(folder.has_value());
        const KnownVm vm = known(*folder);
        SettingsDialog dialog(vm, true, {});
        QSignalSpy saved(&dialog, &SettingsDialog::saved);
        dialog.show();
        visitPages(dialog);
        QVERIFY(dialog.findChild<KMessageWidget *>(u"running"_s) != nullptr);
        picture(dialog, u"settings"_s);
        auto *warning = dialog.findChild<KMessageWidget *>(u"hardwarewarning"_s);
        QVERIFY(warning->isHidden());
        dialog.findChild<SizeEdit *>(u"memory"_s)->setBytes(777 * MiB);
        dialog.findChild<QSpinBox *>(u"cores"_s)->setValue(3);
        dialog.findChild<QPlainTextEdit *>(u"description"_s)->setPlainText(u"two\nlines"_s);
        auto *video = dialog.findChild<QComboBox *>(u"video"_s);
        // SCR-24: several screens only with VirtIO.
        auto *screens = dialog.findChild<QSpinBox *>(u"screens"_s);
        QVERIFY(!screens->isEnabled());
        video->setCurrentIndex(1 - video->currentIndex());
        QVERIFY(screens->isEnabled());
        screens->setValue(2);
        video->setCurrentIndex(1 - video->currentIndex());
        QVERIFY(!screens->isEnabled() && screens->value() == 1);
        video->setCurrentIndex(1 - video->currentIndex());
        screens->setValue(3);
        QVERIFY(!warning->isHidden());
        dialog.findChild<QCheckBox *>(u"tablet"_s)->setChecked(false);
        dialog.findChild<QSpinBox *>(u"shutdowntimeout"_s)->setValue(12);
        dialog.findChild<QPlainTextEdit *>(u"extraargs"_s)->setPlainText(u"-name\nx,debug-threads=on\n"_s);

        auto *drives = dialog.findChild<QTreeWidget *>(u"drives"_s);
        auto *boot = dialog.findChild<QListWidget *>(u"boot"_s);
        QCOMPARE(drives->topLevelItemCount(), 2);
        const QList<QAction *> actions = dialog.findChild<QPushButton *>(u"adddrive"_s)->menu()->actions();
        for (QAction *action : actions) {
            if (action->objectName() == "addcdrom"_L1) {
                action->trigger();
            }
        }
        QCOMPARE(drives->topLevelItemCount(), 3);
        QCOMPARE(boot->count(), 3);
        QCOMPARE(boot->item(2)->checkState(), Qt::Unchecked);
        boot->setCurrentRow(1);
        dialog.findChild<QPushButton *>(u"bootup"_s)->click();
        QCOMPARE(boot->item(0)->text(), u"cd0"_s);

        auto *network = dialog.findChild<QTreeWidget *>(u"network"_s);
        dialog.findChild<QPushButton *>(u"addnic"_s)->click();
        QCOMPARE(network->topLevelItemCount(), 2);
        network->setCurrentItem(network->topLevelItem(0));
        dialog.findChild<QPushButton *>(u"addforward"_s)->click();
        for (const QString &text : {u"nonsense"_s, u"tcp:2222:22"_s}) {
            if (text != "nonsense"_L1) {
                dialog.findChild<QPushButton *>(u"addforward"_s)->click();
            }
            auto *input = waitForDialog<QInputDialog>();
            QVERIFY(input != nullptr);
            input->setTextValue(text);
            input->accept();
            QTRY_VERIFY(waitForInputGone());
            QCOMPARE(dialog.findChild<KMessageWidget *>(u"message"_s)->isHidden(), false);
        }
        QCOMPARE(network->topLevelItem(0)->childCount(), 1);

        // SER-11: a port that was chosen before stays in the list without its adapter.
        auto *serial = dialog.findChild<QComboBox *>(u"serial"_s);
        QVERIFY(serial->isEnabled() && serial->currentData().toString().isEmpty());
        serial->addItem(u"pvm-not-there"_s, u"/dev/pvm-not-there"_s);
        serial->setCurrentIndex(serial->count() - 1);

        // NIC-10 to NIC-13: the second card goes first, on an internal network, without its cable.
        network->setCurrentItem(network->topLevelItem(1));
        const QString second = network->topLevelItem(1)->text(0);
        auto *kind = dialog.findChild<QComboBox *>(u"linkkind"_s);
        kind->setCurrentIndex(kind->findData(static_cast<int>(NicBackend::Internal)));
        QCOMPARE(dialog.findChild<QPushButton *>(u"addforward"_s)->isEnabled(), false);
        dialog.findChild<QComboBox *>(u"linkhostinterface"_s)->setEditText(u"vmhost9"_s);
        QVERIFY(dialog.findChild<QLabel *>(u"linknote"_s)->text().contains(u"no interface vmhost9 yet"_s));
        // NET-22: a stand-in for nmcli, that the button calls with the address in the field.
        auto *prepare = dialog.findChild<QPushButton *>(u"linkprepare"_s);
        QVERIFY(!prepare->isHidden());
        const QTemporaryDir standIns;
        const QString called = standIns.filePath(u"called"_s);
        QFile tool(standIns.filePath(u"nmcli"_s));
        QVERIFY(tool.open(QIODevice::WriteOnly) && tool.write("#!/bin/sh\necho \"$@\" > '" + called.toUtf8() + "'\necho no >&2\nexit 1\n") > 0);
        tool.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        tool.close();
        qputenv("PLASMA_VM_NMCLI", tool.fileName().toUtf8());
        dialog.findChild<QLineEdit *>(u"linkaddress"_s)->setText(u"10.211.7.1/24"_s);
        prepare->click();
        QVERIFY(!prepare->isEnabled());
        QTRY_VERIFY(dialog.findChild<KMessageDialog *>() != nullptr);
        dialog.findChild<KMessageDialog *>()->reject();
        qunsetenv("PLASMA_VM_NMCLI");
        QVERIFY(prepare->isEnabled());
        QFile record(called);
        QVERIFY(record.open(QIODevice::ReadOnly));
        QVERIFY(record.readAll().contains("ifname vmhost9 con-name vmhost9 ipv4.method manual ipv4.addresses 10.211.7.1/24"));
        dialog.findChild<QComboBox *>(u"linkuse"_s)->setCurrentIndex(1);
        dialog.findChild<QSpinBox *>(u"linkvlan"_s)->setValue(30);
        // NET-31, NET-33, NET-34: a list that is not one is refused when the settings are saved.
        auto *use = dialog.findChild<QComboBox *>(u"linkuse"_s);
        auto *trunk = dialog.findChild<QLineEdit *>(u"linktrunk"_s);
        QVERIFY(trunk->isHidden());
        use->setCurrentIndex(2);
        QVERIFY(!trunk->isHidden() && dialog.findChild<QSpinBox *>(u"linkvlan"_s)->isHidden());
        QTest::keyClicks(trunk, u"30-20"_s);
        QCOMPARE(trunk->text(), u"30-20"_s);
        dialog.accept();
        QVERIFY(!dialog.isHidden());
        trunk->clear();
        QTest::keyClicks(trunk, u"20, 10,21"_s);
        dialog.findChild<QPushButton *>(u"linkquality"_s)->click();
        auto *quality = dialog.findChild<LinkQualityDialog *>();
        QVERIFY(quality != nullptr);
        quality->findChild<QSpinBox *>(u"delay1"_s)->setValue(20);
        quality->findChild<QSpinBox *>(u"jitter1"_s)->setValue(500);
        quality->findChild<QDoubleSpinBox *>(u"loss1"_s)->setValue(1.5);
        QVERIFY(quality->findChild<QSpinBox *>(u"delay2"_s)->isHidden());
        const LinkQuality same{20, 20, 15, 0};
        QVERIFY(quality->toGuest() == same && quality->fromGuest() == same);
        quality->findChild<QCheckBox *>(u"samequality"_s)->click();
        QVERIFY(quality->toGuest() == same && quality->fromGuest() == LinkQuality{});
        picture(*quality, u"LinkQuality"_s);
        quality->accept();
        const NetworkPort port = dialog.findChild<NetworkLinkEdit *>(u"niclink"_s)->link().port;
        QVERIFY(port.use == PortUse::Trunk && port.trunk == u"10,20-21"_s && port.vlan == 0);
        QVERIFY(port.toGuest == same && port.fromGuest == LinkQuality{});
        QVERIFY(!network->findItems(u"trunk"_s, Qt::MatchContains | Qt::MatchRecursive, 1).isEmpty()
                || !network->findItems(u"trunk"_s, Qt::MatchContains | Qt::MatchRecursive, 2).isEmpty());
        use->setCurrentIndex(3);
        dialog.findChild<QSpinBox *>(u"linkvlan"_s)->setValue(7);
        QCOMPARE(dialog.findChild<NetworkLinkEdit *>(u"niclink"_s)->link().port.mirror.vlan, 7);
        use->setCurrentIndex(1);
        dialog.findChild<QSpinBox *>(u"linkvlan"_s)->setValue(30);
        // Every letter of a name goes through the list, and the cursor stays where it is.
        auto *name = dialog.findChild<QComboBox *>(u"linknetwork"_s)->lineEdit();
        name->clear();
        QTest::keyClicks(name, u"lab"_s);
        name->setCursorPosition(1);
        QTest::keyClicks(name, u"xy"_s);
        QCOMPARE(name->text(), u"lxyab"_s);
        dialog.findChild<QCheckBox *>(u"cable"_s)->click();
        dialog.findChild<QPushButton *>(u"nicup"_s)->click();
        QCOMPARE(network->topLevelItem(0)->text(0), second);
        QCOMPARE(network->currentItem(), network->topLevelItem(0));
        QVERIFY(!dialog.findChild<QPushButton *>(u"nicup"_s)->isEnabled());
        const auto *model = qobject_cast<KPageWidgetModel *>(dialog.findChild<KPageWidget *>()->model());
        for (int row = 0; row < model->rowCount(); ++row) {
            KPageWidgetItem *page = model->item(model->index(row, 0));
            if (page->widget()->isAncestorOf(network)) {
                dialog.setCurrentPage(page);
            }
        }
        QCoreApplication::processEvents();
        picture(dialog, u"settings-network"_s);

        dialog.accept();
        QTRY_COMPARE(saved.size(), 1);
        const VmConfig config = VmStore::load(*folder).value();
        QCOMPARE(config.memory.sizeMiB, 777);
        QCOMPARE(config.nics.at(0).id, second);
        QCOMPARE(VmManager::linkOf(config.nics.at(0)),
                 (VmManager::NicLink{NicBackend::Internal, {}, u"lxyab"_s, u"vmhost9"_s, {.use = PortUse::Vlan, .vlan = 30, .toGuest = {20, 20, 15, 0}}}));
        QVERIFY(!config.nics.at(0).cable && config.nics.at(1).cable);
        QVERIFY(config.serials.at(0).backend == SerialBackend::Host);
        QCOMPARE(config.serials.at(0).device, u"/dev/pvm-not-there"_s);
        QCOMPARE(config.nics.at(1).forwards.size(), 1);
        QCOMPARE(config.cpu.total(), 3);
        QCOMPARE(config.description, u"two\nlines"_s);
        QVERIFY(config.video.model != vm.config->video.model);
        QCOMPARE(config.video.screens, 3);
        QVERIFY(!config.input.tablet);
        QCOMPARE(config.lifecycle.shutdownTimeoutSec, 12);
        QCOMPARE(config.extraArgs.size(), 2);
        QCOMPARE(config.cdroms.size(), 2);
        QCOMPARE(Allocator::bootOrder(config), (QStringList{u"cd0"_s, u"disk0"_s}));
        QCOMPARE(config.nics.size(), 2);
        QVERIFY(config.nics.at(0).mac != config.nics.at(1).mac);
        QCOMPARE(config.nics.at(1).forwards.size(), 1);
        QCOMPARE(config.revision, vm.config->revision + 1);
    }

    // SET-5 to SET-7, HW-5, TPM-3, FW-5.
    void settingsChangeHardware()
    {
        TestSupport::writeFirmware(QDir::homePath() + u"/fw"_s);
        qputenv("PLASMA_VM_FIRMWARE_DIRS", (QDir::homePath() + u"/fw/system"_s).toUtf8());
        const auto restore = qScopeGuard([] {
            qunsetenv("PLASMA_VM_FIRMWARE_DIRS");
        });
        VmManager::CreateRequest request;
        request.options.name = u"hardware"_s;
        request.options.memoryMiB = 256;
        request.options.hardware = Profiles::hardware(u"win11"_s, false);
        request.disk = newDisk(64);
        const Result<QString> folder = VmManager::create(request);
        QVERIFY2(folder.has_value(), folder ? "" : qPrintable(folder.error().fullText()));
        const QString store = *folder + u"/uefi/variables.fd"_s;

        const auto open = [](SettingsDialog &dialog) {
            dialog.show();
            visitPages(dialog);
            // The chipset can be changed once QEMU has told its machine types.
            QTRY_VERIFY(dialog.findChild<QComboBox *>(u"chipset"_s)->isEnabled());
        };
        const auto choose = [](SettingsDialog &dialog, const QString &name, auto choice) {
            auto *list = dialog.findChild<QComboBox *>(name);
            const int index = list->findData(static_cast<int>(choice));
            QVERIFY(index >= 0);
            list->setCurrentIndex(index);
        };
        const auto pick = [](SettingsDialog &dialog, const QString &button, auto choice) {
            const QList<QAction *> actions = dialog.findChild<QPushButton *>(button)->menu()->actions();
            for (QAction *action : actions) {
                if (action->data().toInt() == static_cast<int>(choice)) {
                    action->trigger();
                    return;
                }
            }
            QFAIL("not in the menu");
        };
        const auto warning = [](SettingsDialog &dialog) {
            const auto *message = dialog.findChild<KMessageWidget *>(u"hardwarewarning"_s);
            return message->isHidden() ? QString() : message->text();
        };
        {
            SettingsDialog dialog(known(*folder), false, {});
            open(dialog);
            QVERIFY(dialog.config() == *known(*folder).config);
            auto *drives = dialog.findChild<QTreeWidget *>(u"drives"_s);
            drives->setCurrentItem(drives->topLevelItem(0));
            pick(dialog, u"connection"_s, DiskBus::Nvme);
            QVERIFY(dialog.config().disks.at(0).bus == DiskBus::Nvme);
            QVERIFY(warning(dialog).contains(u"NVMe"_s));
            // SET-7: a new card is like the one that is there.
            dialog.findChild<QPushButton *>(u"addnic"_s)->click();
            QVERIFY(dialog.config().nics.at(1).model == NicModel::E1000);
            auto *network = dialog.findChild<QTreeWidget *>(u"network"_s);
            network->setCurrentItem(network->topLevelItem(1));
            pick(dialog, u"nicmodel"_s, NicModel::Vmxnet3);
            QVERIFY(dialog.config().nics.at(1).model == NicModel::Vmxnet3);
            choose(dialog, u"sound"_s, SoundModel::Es1370);
            QVERIFY(dialog.config().sound.pci.has_value());

            // Another chipset and back: every device is where it was.
            const VmConfig before = dialog.config();
            choose(dialog, u"chipset"_s, Chipset::I440fx);
            const VmConfig old = dialog.config();
            QVERIFY(old.check().has_value());
            QVERIFY(old.machine.chipset == Chipset::I440fx);
            QVERIFY(old.machine.version.startsWith("pc-i440fx-"_L1));
            QVERIFY(old.disks.at(0).bus != DiskBus::Nvme);
            QVERIFY(!old.tpm.enabled && !old.uefi->secureBoot);
            QVERIFY(warning(dialog).contains(u"no TPM"_s));
            QTest::qWait(500);
            picture(dialog, u"settings-hardware"_s);
            choose(dialog, u"chipset"_s, Chipset::Q35);
            QVERIFY(dialog.config() == before);

            // Taking away the TPM asks first.
            dialog.findChild<QCheckBox *>(u"tpm"_s)->setChecked(false);
            dialog.accept();
            auto *question = waitForDialog<KMessageDialog>();
            QVERIFY(question != nullptr);
            question->reject();
            QTRY_VERIFY(waitForDialogGone());
            QVERIFY(dialog.isVisible());
            QVERIFY(known(*folder).config->tpm.enabled);
            dialog.findChild<QCheckBox *>(u"tpm"_s)->setChecked(true);
            dialog.findChild<QCheckBox *>(u"secureboot"_s)->setChecked(false);
            QVERIFY(warning(dialog).contains(u"backup"_s));
            QSignalSpy saved(&dialog, &SettingsDialog::saved);
            dialog.accept();
            QTRY_COMPARE(saved.size(), 1);
        }
        VmConfig config = *known(*folder).config;
        QVERIFY(config.disks.at(0).bus == DiskBus::Nvme);
        QVERIFY(config.uefi && !config.uefi->secureBoot);
        QCOMPARE(QFileInfo(store).size(), 128 * 1024);
        QCOMPARE(QFileInfo(store + u".1.bak"_s).size(), 256 * 1024);
        {
            // A running VM has its variable store open.
            SettingsDialog dialog(known(*folder), true, {});
            dialog.show();
            visitPages(dialog);
            for (const QString &name : {u"chipset"_s, u"firmware"_s, u"secureboot"_s, u"resetuefi"_s}) {
                QVERIFY2(!dialog.findChild<QWidget *>(name)->isEnabled(), qPrintable(name));
            }
        }
        {
            // Resetting only takes place when the dialog saves.
            TestSupport::writeTestFile(store, "boot entries of the guest");
            SettingsDialog dialog(known(*folder), false, {});
            open(dialog);
            for (const bool agree : {false, true}) {
                dialog.findChild<QPushButton *>(u"resetuefi"_s)->click();
                auto *question = waitForDialog<KMessageDialog>();
                QVERIFY(question != nullptr);
                if (agree) {
                    buttonWithText(question, u"Reset"_s)->click();
                } else {
                    question->reject();
                }
                QTRY_VERIFY(waitForDialogGone());
                QCOMPARE(warning(dialog).contains(u"backup"_s), agree);
            }
            QVERIFY(!QFileInfo::exists(store + u".2.bak"_s));
            QSignalSpy saved(&dialog, &SettingsDialog::saved);
            dialog.accept();
            QTRY_COMPARE(saved.size(), 1);
            QCOMPARE(QFileInfo(store).size(), 128 * 1024);
            QVERIFY(QFileInfo::exists(store + u".2.bak"_s));
        }
        {
            // A store that cannot be made: nothing changes.
            qputenv("PLASMA_VM_FIRMWARE_DIRS", "/nonexistent");
            SettingsDialog dialog(known(*folder), false, {});
            open(dialog);
            dialog.findChild<QCheckBox *>(u"secureboot"_s)->setChecked(true);
            dialog.accept();
            QTRY_VERIFY(!dialog.findChild<KMessageWidget *>(u"message"_s)->isHidden());
            QVERIFY(!known(*folder).config->uefi->secureBoot);
            QCOMPARE(QFileInfo(store).size(), 128 * 1024);
            dialog.reject();
        }
    }

    // HW-7: floppy drives in the settings and in the overview.
    void floppyDrives()
    {
        VmManager::CreateRequest request;
        request.options.name = u"floppies"_s;
        request.options.memoryMiB = 32;
        request.options.hardware = Profiles::hardware(u"msdos"_s, false);
        request.options.hardware.chipset = Chipset::I440fx;
        request.options.hardware.floppies = 1;
        request.options.hardware.disk = DiskBus::Ide;
        request.options.hardware.nic = NicModel::Pcnet;
        request.disk = newDisk(64);
        const Result<QString> folder = VmManager::create(request);
        QVERIFY2(folder.has_value(), folder ? "" : qPrintable(folder.error().fullText()));
        const QString image = QDir::homePath() + u"/disk1.img"_s;
        TestSupport::writeTestFile(image, QByteArray(1474560, 'f'));

        SettingsDialog dialog(known(*folder), false, {});
        QSignalSpy saved(&dialog, &SettingsDialog::saved);
        dialog.show();
        visitPages(dialog);
        auto *drives = dialog.findChild<QTreeWidget *>(u"drives"_s);
        QCOMPARE(drives->topLevelItemCount(), 2);
        const QList<QAction *> actions = dialog.findChild<QPushButton *>(u"adddrive"_s)->menu()->actions();
        for (QAction *action : actions) {
            if (action->objectName() == "addfloppy"_L1) {
                action->trigger();
            }
        }
        QCOMPARE(drives->topLevelItemCount(), 3);
        drives->setCurrentItem(drives->topLevelItem(2));
        QVERIFY(!dialog.findChild<QPushButton *>(u"connection"_s)->isEnabled());
        dialog.findChild<QPushButton *>(u"insert"_s)->click();
        auto *files = waitForDialog<QFileDialog>();
        QVERIFY(files != nullptr);
        files->selectFile(image);
        Q_EMIT files->fileSelected(image);
        files->reject();
        QVERIFY(dialog.findChild<QPushButton *>(u"eject"_s)->isEnabled());
        auto *writeProtected = dialog.findChild<QCheckBox *>(u"writeprotected"_s);
        QVERIFY(writeProtected->isEnabled() && !writeProtected->isChecked());
        writeProtected->click();
        dialog.accept();
        QTRY_COMPARE(saved.size(), 1);
        const VmConfig config = *known(*folder).config;
        QCOMPARE(config.floppies.size(), 2);
        QCOMPARE(config.floppies.at(1).file, image);
        QVERIFY(config.floppies.at(1).readOnly);

        VmMonitor monitor;
        MainWindow window(&monitor);
        window.show();
        monitor.start();
        QTRY_VERIFY(monitor.isLoaded());
        window.selectVm(*folder);
        QTRY_VERIFY(window.findChild<QPushButton *>(u"eject-fd1"_s) != nullptr);
        QVERIFY(!window.findChild<QPushButton *>(u"eject-fd0"_s)->isEnabled());
        window.findChild<QPushButton *>(u"eject-fd1"_s)->click();
        QTRY_VERIFY(known(*folder).config->floppies.at(1).file.isEmpty());
        window.close();
    }

    // SET-3
    void settingsNoticeOtherChanges()
    {
        const Result<QString> folder = makeVm(u"shared"_s);
        QVERIFY(folder.has_value());
        const KnownVm vm = known(*folder);
        SettingsDialog dialog(vm, false, {});
        QSignalSpy saved(&dialog, &SettingsDialog::saved);
        dialog.show();
        visitPages(dialog);
        VmConfig other = *vm.config;
        other.memory.sizeMiB = 512;
        QVERIFY(VmStore::save(*folder, other).has_value());
        dialog.findChild<QSpinBox *>(u"cores"_s)->setValue(4);
        dialog.accept();
        auto *message = dialog.findChild<KMessageWidget *>(u"message"_s);
        QTRY_VERIFY(!message->isHidden());
        QCOMPARE(message->actions().size(), 1);
        QCOMPARE(VmStore::load(*folder)->memory.sizeMiB, 512);
        message->actions().constFirst()->trigger();
        QTRY_COMPARE(dialog.findChild<SizeEdit *>(u"memory"_s)->bytes(), 512 * MiB);
        dialog.findChild<QSpinBox *>(u"cores"_s)->setValue(4);
        dialog.accept();
        QTRY_COMPARE(saved.size(), 1);
        QCOMPARE(VmStore::load(*folder)->cpu.total(), 4);
        QCOMPARE(VmStore::load(*folder)->memory.sizeMiB, 512);
    }

    // Images of disks that never made it into the configuration do not stay behind.
    // STO-6: the size changes at once, also when the settings are cancelled afterwards.
    void settingsGrowDisk()
    {
        const Result<QString> folder = makeVm(u"grow"_s);
        QVERIFY(folder.has_value());
        const KnownVm vm = known(*folder);
        const auto size = [&] {
            return VmManager::diskSize(vm, vm.config->disks.at(0)).value_or(0);
        };
        const qint64 before = size();
        SettingsDialog dialog(vm, false, {});
        dialog.show();
        visitPages(dialog);
        auto *drives = dialog.findChild<QTreeWidget *>(u"drives"_s);
        drives->setCurrentItem(drives->topLevelItem(0));
        auto *grow = dialog.findChild<QPushButton *>(u"grow"_s);
        QVERIFY(grow->isEnabled());
        grow->click();
        QDialog *question = nullptr;
        QTRY_VERIFY((question = dialog.findChild<QDialog *>(u"growdisk"_s)) != nullptr && question->isVisible());
        picture(*question, u"grow"_s);
        const QPushButton *accept = question->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
        QVERIFY(!accept->isEnabled());
        auto *wanted = question->findChild<SizeEdit *>(u"newsize"_s);
        QCOMPARE(wanted->bytes(), before);
        wanted->setBytes(before + (5 * MiB));
        QVERIFY(accept->isEnabled());
        question->accept();
        const auto *message = dialog.findChild<KMessageWidget *>(u"message"_s);
        QTRY_VERIFY(!message->isHidden());
        QVERIFY2(message->messageType() == KMessageWidget::Positive, qPrintable(message->text()));
        dialog.reject();
        QCOMPARE(size(), before + (5 * MiB));
    }

    // STO-10.
    void speedLimits()
    {
        const Result<QString> folder = makeVm(u"limited"_s);
        QVERIFY(folder.has_value());
        VmConfig config = VmStore::load(*folder).value();
        // Not a round number of MiB: it stays as it is until somebody changes it.
        config.disks[0].limits.totalKiB = 1234567;
        QVERIFY(VmStore::save(*folder, config).has_value());
        config = VmStore::load(*folder).value();
        SettingsDialog dialog(known(*folder), false, {});
        dialog.show();
        showPageWith(dialog, u"drives"_s);
        auto *kind = dialog.findChild<QComboBox *>(u"disklimit"_s);
        auto *together = dialog.findChild<QDoubleSpinBox *>(u"limitspeed"_s);
        auto *reading = dialog.findChild<QDoubleSpinBox *>(u"limitreadspeed"_s);
        auto *operations = dialog.findChild<QSpinBox *>(u"limitwriteoperations"_s);
        QVERIFY(together->isVisible() && !reading->isVisible());
        QCOMPARE(dialog.config(), config);
        dialog.findChild<QCheckBox *>(u"diskdiscard"_s)->click();
        QCOMPARE(dialog.config().disks.at(0).limits.totalKiB, 1234567);
        together->setValue(20);
        QCOMPARE(dialog.config().disks.at(0).limits.totalKiB, 20480);
        const auto choose = [kind](int index) {
            kind->setCurrentIndex(index);
            Q_EMIT kind->activated(index);
            QCoreApplication::processEvents();
        };
        choose(2);
        QVERIFY(!together->isVisible() && reading->isVisible() && operations->isVisible());
        QCOMPARE(dialog.config().disks.at(0).limits, DiskLimits{});
        reading->setValue(1.5);
        operations->setValue(500);
        QCOMPARE(dialog.config().disks.at(0).limits, (DiskLimits{.readKiB = 1536, .writeOperations = 500}));
        picture(dialog, u"settings-speedlimit"_s);
        choose(0);
        QVERIFY(!reading->isVisible());
        QCOMPARE(dialog.config().disks.at(0).limits, DiskLimits{});
        dialog.reject();
    }

    // STO-11, STO-13, STO-15.
    void encryptedDisks()
    {
        TestSupport::InventedWallet wallet;
        QVERIFY(wallet.works);
        const Result<QString> folder = makeVm(u"safe"_s);
        QVERIFY(folder.has_value());
        QString key;
        {
            SettingsDialog dialog(known(*folder), false, {});
            QSignalSpy saved(&dialog, &SettingsDialog::saved);
            dialog.show();
            showPageWith(dialog, u"drives"_s);
            auto *drives = dialog.findChild<QTreeWidget *>(u"drives"_s);
            auto *change = dialog.findChild<QPushButton *>(u"diskpasswordchange"_s);
            QVERIFY(!change->isVisible());
            const auto addDisk = [&dialog](bool isFirst) {
                dialog.findChild<QPushButton *>(u"adddrive"_s)->menu()->actions().constFirst()->trigger();
                auto *question = dialog.findChild<QDialog *>(u"newdisk"_s);
                question->findChild<SizeEdit *>()->setBytes(32 * MiB);
                question->findChild<QCheckBox *>(u"encrypt"_s)->click();
                const QPushButton *accept = question->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
                if (isFirst) {
                    QVERIFY(!accept->isEnabled());
                    const QList<QLineEdit *> fields = question->findChild<QWidget *>(u"newpassword"_s)->findChildren<QLineEdit *>();
                    fields.at(0)->setText(DiskPassword);
                    fields.at(1)->setText(DiskPassword);
                }
                picture(*question, isFirst ? u"newdisk-first"_s : u"newdisk-second"_s);
                QVERIFY(accept->isEnabled());
                question->accept();
                // So that the next one is not mistaken for this one.
                question->setObjectName(QString());
            };
            addDisk(true);
            QTRY_COMPARE_WITH_TIMEOUT(drives->topLevelItemCount(), 2, 60000);
            // The second gets the password of the first, which nobody saved yet.
            addDisk(false);
            QTRY_COMPARE_WITH_TIMEOUT(drives->topLevelItemCount(), 3, 60000);
            drives->setCurrentItem(drives->topLevelItem(1));
            QVERIFY(change->isVisible() && !change->isEnabled());
            picture(dialog, u"settings-encrypted"_s);
            dialog.accept();
            QTRY_COMPARE_WITH_TIMEOUT(saved.size(), 1, 60000);
            QTRY_VERIFY(!dialog.isVisible());
        }
        const VmConfig config = VmStore::load(*folder).value();
        QVERIFY(!config.disks.at(0).encrypted && config.disks.at(1).encrypted && config.disks.at(2).encrypted);

        QWidget window;
        const DiskPasswordAsker asker(&window);
        window.show();
        std::optional<Status> done;
        const auto check = [&] {
            done.reset();
            runInBackground(
                &window,
                [folder = *folder, config] {
                    return EncryptedDisks::check(folder, config);
                },
                [&done](const Status &status) {
                    done = status;
                });
        };
        const auto answer = [](const QString &password, bool remember) {
            auto *dialog = waitForDialog<KPasswordDialog>();
            QVERIFY(dialog != nullptr);
            picture(*dialog, remember ? u"password-again"_s : u"password"_s);
            QVERIFY(dialog->prompt().contains(u"safe"_s));
            dialog->setPassword(password);
            dialog->setKeepPassword(remember);
            QPushButton *button = dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
            QTRY_VERIFY(button->isEnabled());
            // It deletes itself.
            const QPointer<KPasswordDialog> gone(dialog);
            button->click();
            QTRY_VERIFY(gone.isNull());
        };
        check();
        answer(u"not this one"_s, false);
        QVERIFY(!done);
        QTRY_VERIFY_WITH_TIMEOUT(waitForDialog<KPasswordDialog>() != nullptr, 20000);
        QVERIFY(wallet.passwords().isEmpty());
        answer(DiskPassword, true);
        QTRY_VERIFY_WITH_TIMEOUT(done.has_value(), 60000);
        QVERIFY(done->has_value());
        QCOMPARE(wallet.passwords().values(), QStringList{DiskPassword});
        // From the wallet, without a question.
        check();
        QTRY_VERIFY_WITH_TIMEOUT(done.has_value(), 60000);
        QVERIFY(done->has_value());

        // The wallet follows another password.
        {
            SettingsDialog dialog(known(*folder), false, {});
            dialog.show();
            showPageWith(dialog, u"drives"_s);
            auto *drives = dialog.findChild<QTreeWidget *>(u"drives"_s);
            drives->setCurrentItem(drives->topLevelItem(1));
            auto *change = dialog.findChild<QPushButton *>(u"diskpasswordchange"_s);
            QVERIFY(change->isVisible() && change->isEnabled());
            change->click();
            auto *question = waitForDialog<KNewPasswordDialog>();
            QVERIFY(question != nullptr);
            picture(*question, u"password-new"_s);
            const QList<QLineEdit *> fields = question->findChildren<QLineEdit *>();
            fields.at(0)->setText(OtherPassword);
            fields.at(1)->setText(OtherPassword);
            question->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
            const auto *message = dialog.findChild<KMessageWidget *>(u"message"_s);
            QTRY_VERIFY_WITH_TIMEOUT(!message->isHidden(), 90000);
            QVERIFY2(message->messageType() == KMessageWidget::Positive, qPrintable(message->text()));
            QCOMPARE(wallet.passwords().values(), QStringList{OtherPassword});
            dialog.reject();
        }

        // Without an answer nothing happens, and that is no error to show.
        wallet.wallet.enabled = false;
        check();
        auto *dialog = waitForDialog<KPasswordDialog>();
        QVERIFY(dialog != nullptr);
        QVERIFY(dialog->findChild<QCheckBox *>(u"keepCheckBox"_s) == nullptr || !dialog->findChild<QCheckBox *>(u"keepCheckBox"_s)->isVisible());
        dialog->reject();
        QTRY_VERIFY(done.has_value());
        QVERIFY(!done->has_value());
        QCOMPARE(done->error().code, ErrorCode::Cancelled);
        window.close();
    }

    // SER-12, HW-15, HW-16, STO-8, STO-9, NET-26, NET-27, LIFE-15, LIFE-16.
    void settingsOptions()
    {
        const Result<QString> folder = makeVm(u"options"_s);
        QVERIFY(folder.has_value());
        // Marked before, because switching it on in the dialog also asks systemd for a unit.
        VmConfig marked = VmStore::load(*folder).value();
        marked.lifecycle.autostart = true;
        QVERIFY(VmStore::save(*folder, marked).has_value());
        SettingsDialog dialog(known(*folder), false, {});
        QSignalSpy saved(&dialog, &SettingsDialog::saved);
        dialog.show();
        visitPages(dialog);
        const auto showPageOf = [&dialog](const QString &name, const QString &pictureName) {
            showPageWith(dialog, name, pictureName);
        };
        const auto check = [&dialog](const QString &name) {
            return dialog.findChild<QCheckBox *>(name);
        };
        QVERIFY(!check(u"balloon"_s)->isChecked() && check(u"rng"_s)->isChecked());
        check(u"balloon"_s)->click();
        showPageOf(u"balloon"_s, u"settings-resources"_s);
        check(u"rng"_s)->click();
        showPageOf(u"rng"_s, u"settings-machine"_s);

        auto *cache = dialog.findChild<QComboBox *>(u"diskcache"_s);
        QVERIFY(cache->isVisibleTo(cache->parentWidget()) && cache->currentData().toInt() == static_cast<int>(DiskCache::Standard));
        cache->setCurrentIndex(cache->findData(static_cast<int>(DiskCache::None)));
        Q_EMIT cache->activated(cache->currentIndex());
        QVERIFY(!check(u"diskssd"_s)->isEnabled());
        check(u"diskiothread"_s)->click();
        check(u"diskdiscard"_s)->click();
        showPageOf(u"diskcache"_s, u"settings-drives"_s);

        auto *serials = dialog.findChild<QTreeWidget *>(u"serials"_s);
        auto *addSerial = dialog.findChild<QPushButton *>(u"addserial"_s);
        QCOMPARE(serials->topLevelItemCount(), 1);
        while (addSerial->isEnabled()) {
            addSerial->click();
        }
        QCOMPARE(serials->topLevelItemCount(), Limits::MaxSerials);
        auto *device = dialog.findChild<QComboBox *>(u"serial"_s);
        device->addItem(u"pvm-not-there"_s, u"/dev/pvm-not-there"_s);
        device->setCurrentIndex(device->count() - 1);
        QVERIFY(serials->topLevelItem(3)->text(2).contains(u"pvm-not-there"_s));
        serials->setCurrentItem(serials->topLevelItem(1));
        QVERIFY(device->currentData().toString().isEmpty());
        dialog.findChild<QPushButton *>(u"removeserial"_s)->click();
        QCOMPARE(serials->topLevelItemCount(), 3);
        showPageOf(u"serials"_s, u"settings-serial"_s);

        auto *mac = dialog.findChild<QLineEdit *>(u"mac"_s);
        const QString before = mac->text();
        dialog.findChild<QPushButton *>(u"newmac"_s)->click();
        QVERIFY(mac->text() != before && mac->text().startsWith(u"52:54:00:"_s));
        mac->clear();
        QTest::keyClicks(mac, u"52:54:00:AA:bb:01"_s);
        auto *mtu = dialog.findChild<QSpinBox *>(u"mtu"_s);
        QCOMPARE(mtu->value(), mtu->minimum());
        mtu->setValue(1400);
        showPageOf(u"mtu"_s, u"settings-network-options"_s);

        auto *order = dialog.findChild<QSpinBox *>(u"startorder"_s);
        QVERIFY(order->isEnabled());
        check(u"autostart"_s)->click();
        QVERIFY(!order->isEnabled());
        check(u"autostart"_s)->click();
        order->setValue(2);
        dialog.findChild<QSpinBox *>(u"startdelay"_s)->setValue(15);
        check(u"protected"_s)->click();
        QVERIFY(check(u"pauseatsleep"_s)->isChecked());
        check(u"pauseatsleep"_s)->click();
        auto *schedule = dialog.findChild<QComboBox *>(u"autosnapshots"_s);
        auto *keep = dialog.findChild<QSpinBox *>(u"keepsnapshots"_s);
        QVERIFY(schedule->currentIndex() == 0 && !keep->isEnabled());
        schedule->setCurrentIndex(schedule->findData(static_cast<int>(SnapshotSchedule::Day)));
        QVERIFY(keep->isEnabled());
        keep->setValue(5);
        showPageOf(u"protected"_s, u"settings-start"_s);

        dialog.accept();
        QTRY_COMPARE(saved.size(), 1);
        const VmConfig config = VmStore::load(*folder).value();
        QVERIFY(config.memory.balloon.has_value() && !config.rng.enabled);
        QVERIFY((config.lifecycle.autoSnapshots == AutoSnapshotConfig{SnapshotSchedule::Day, 5}));
        QVERIFY(QFile::exists(UserUnits::filePath(AutoSnapshots::timerName())));
        QVERIFY(config.disks.at(0).cache == DiskCache::None && config.disks.at(0).ioThread && !config.disks.at(0).discard);
        QCOMPARE(config.serials.size(), 3);
        QCOMPARE(config.serials.at(2).device, u"/dev/pvm-not-there"_s);
        QCOMPARE(config.nics.at(0).mac, u"52:54:00:aa:bb:01"_s);
        QCOMPARE(config.nics.at(0).mtu, 1400);
        QCOMPARE(config.lifecycle, (LifecycleConfig{true, config.lifecycle.shutdownTimeoutSec, 2, 15, true, false, {SnapshotSchedule::Day, 5}}));
        QVERIFY(!VmManager::remove(known(*folder), false).has_value());
        QVERIFY(QFile::exists(VmStore::configPath(*folder)));
    }

    // CARD-1, CARD-11.
    void cardsPage()
    {
        const InventedCards invented;
        addGraphics(invented);
        addDividable(invented, 0);
        invented.write(u"lib/modules/6.0-test/modules.dep"_s, "kernel/drivers/vfio/pci/vfio-pci.ko:\n");
        qputenv("PLASMA_VM_HOST_ROOT", invented.root().toLocal8Bit());
        const auto back = qScopeGuard([] {
            qunsetenv("PLASMA_VM_HOST_ROOT");
        });
        const Result<QString> folder = makeVm(u"cards"_s);
        QVERIFY(folder.has_value());
        SettingsDialog dialog(known(*folder), false, {});
        QSignalSpy saved(&dialog, &SettingsDialog::saved);
        dialog.show();
        showPageWith(dialog, u"addcard"_s, u"settings-cards-empty"_s);
        QVERIFY(dialog.findChild<QLabel *>(u"cardsmissing"_s)->isHidden());
        auto *menu = dialog.findChild<QPushButton *>(u"addcard"_s)->menu();
        const auto choose = [&](qsizetype count, qsizetype number) {
            Q_EMIT menu->aboutToShow();
            QCOMPARE(menu->actions().size(), count);
            QVERIFY(menu->actions().at(number)->isEnabled());
            menu->actions().at(number)->trigger();
            QTRY_VERIFY(dialog.findChild<KMessageDialog *>() != nullptr);
            auto *question = dialog.findChild<KMessageDialog *>();
            if (number == 0) {
                picture(*question, u"settings-cards-question"_s);
            }
            question->done(KMessageDialog::PrimaryAction);
            QTRY_VERIFY(dialog.findChild<KMessageDialog *>() == nullptr);
        };
        // A graphics card, and a network card as a whole or a part of it.
        choose(3, 0);
        choose(2, 1);
        auto *list = dialog.findChild<QTreeWidget *>(u"cards"_s);
        QCOMPARE(list->topLevelItemCount(), 2);
        auto *parts = dialog.findChild<QSpinBox *>(u"cardparts"_s);
        QVERIFY(parts->isEnabled());
        QCOMPARE(parts->maximum(), 7);
        parts->setValue(3);
        showPageWith(dialog, u"addcard"_s, u"settings-cards"_s);
        dialog.accept();
        QTRY_COMPARE(saved.size(), 1);
        const VmConfig config = VmStore::load(*folder).value();
        QCOMPARE(config.cards.size(), 2);
        QCOMPARE(config.cards.constFirst().functions, (QList<int>{0, 1}));
        QVERIFY(config.cards.constLast().part && config.cards.constLast().makeParts == 3 && !config.cards.constLast().mac.isEmpty());

        SettingsDialog again(known(*folder), false, {});
        QSignalSpy savedAgain(&again, &SettingsDialog::saved);
        again.show();
        visitPages(again);
        QVERIFY(again.config() == config);
        list = again.findChild<QTreeWidget *>(u"cards"_s);
        list->setCurrentItem(list->topLevelItem(0));
        again.findChild<QPushButton *>(u"removecard"_s)->click();
        again.accept();
        QTRY_COMPARE(savedAgain.size(), 1);
        QCOMPARE(VmStore::load(*folder).value().cards, QList{config.cards.constLast()});
    }

    // GL-1, GL-3.
    void accelerationSetting()
    {
        const InventedCards invented;
        addGraphics(invented);
        qputenv("PLASMA_VM_HOST_ROOT", invented.root().toLocal8Bit());
        const auto back = qScopeGuard([] {
            qunsetenv("PLASMA_VM_HOST_ROOT");
        });
        const Result<QString> folder = makeVm(u"drawing"_s);
        QVERIFY(folder.has_value());
        SettingsDialog dialog(known(*folder), false, {});
        QSignalSpy saved(&dialog, &SettingsDialog::saved);
        dialog.show();
        visitPages(dialog);
        auto *acceleration = dialog.findChild<QCheckBox *>(u"acceleration"_s);
        auto *renderer = dialog.findChild<QComboBox *>(u"renderer"_s);
        QVERIFY(!acceleration->isChecked() && !renderer->isEnabled());
        if (!acceleration->isEnabled()) {
            auto *model = dialog.findChild<QComboBox *>(u"video"_s);
            QVERIFY(model != nullptr);
            model->setCurrentIndex(model->findData(static_cast<int>(VideoModel::Virtio)));
        }
        acceleration->click();
        QVERIFY(renderer->isEnabled());
        QCOMPARE(renderer->count(), 2);
        renderer->setCurrentIndex(1);
        showPageWith(dialog, u"acceleration"_s, u"settings-acceleration"_s);
        dialog.accept();
        QTRY_COMPARE(saved.size(), 1);
        const VideoConfig video = VmStore::load(*folder).value().video;
        QVERIFY(video.acceleration);
        QCOMPARE(video.renderCard, u"0000:01:00.0"_s);
    }

    // SPC-1, VSK-1, SHM-1, CRD-1.
    void linksPage()
    {
        const Result<QString> folder = makeVm(u"links"_s);
        QVERIFY(folder.has_value());
        qputenv("PLASMA_VM_VSOCK_DEVICE", "/nonexistent/vhost-vsock");
        SettingsDialog dialog(known(*folder), false, {});
        dialog.setTakenVsockNumbers({0, 3, 4});
        QSignalSpy saved(&dialog, &SettingsDialog::saved);
        dialog.show();
        visitPages(dialog);
        QVERIFY(dialog.config() == VmStore::load(*folder).value());
        showPageWith(dialog, u"spicescreen"_s, u"settings-links"_s);
        dialog.findChild<QCheckBox *>(u"spicescreen"_s)->click();
        dialog.findChild<QCheckBox *>(u"vsock"_s)->click();
        const auto *note = dialog.findChild<QLabel *>(u"vsocknote"_s);
        QVERIFY(note->text().contains(u'5') && note->text().contains(u"CONFIG_VHOST_VSOCK"_s));
        auto *size = dialog.findChild<QComboBox *>(u"blocksize"_s);
        QVERIFY(!size->isEnabled());
        dialog.findChild<QLineEdit *>(u"blockname"_s)->setText(u"lab"_s);
        QVERIFY(size->isEnabled() && size->currentData().toInt() == 64);
        size->setCurrentIndex(size->findData(256));
        auto *card = dialog.findChild<QComboBox *>(u"smartcard"_s);
        auto *cards = dialog.findChild<KUrlRequester *>(u"cardfolder"_s);
        QVERIFY(cards->isHidden());
        card->setCurrentIndex(card->findData(static_cast<int>(CardSource::Certificates)));
        QVERIFY(!cards->isHidden());
        showPageWith(dialog, u"spicescreen"_s, u"settings-links-filled"_s);
        dialog.accept();
        auto *message = dialog.findChild<KMessageWidget *>(u"message"_s);
        QTRY_VERIFY(!message->isHidden());
        QCOMPARE(saved.size(), 0);
        cards->setText(u"/invented/cards"_s);
        dialog.accept();
        QTRY_COMPARE(saved.size(), 1);
        const VmConfig config = VmStore::load(*folder).value();
        QVERIFY(config.spiceScreen && config.vsock.number == 5 && config.memoryBlock.name == "lab"_L1 && config.memoryBlock.sizeMiB == 256);
        QCOMPARE(config.smartcard, (SmartcardConfig{CardSource::Certificates, u"/invented/cards"_s, Hardware::usualCertificates(), config.smartcard.pci}));

        SettingsDialog again(known(*folder), false, {});
        again.show();
        visitPages(again);
        QVERIFY(again.config() == config);
    }

    // ADV-1 to ADV-10, with an invented computer (TST-31).
    void advancedPage()
    {
        const QTemporaryDir root;
        const TestSupport::InventedHost host(root.path());
        host.write(u"proc/cpuinfo"_s, "flags : fpu aes vmx\n");
        host.write(u"sys/devices/system/cpu/online"_s, "0-5\n");
        host.write(u"sys/devices/cpu_core/cpus"_s, "0-3\n");
        host.write(u"sys/devices/cpu_atom/cpus"_s, "4-5\n");
        const QByteArray usual = qgetenv("PLASMA_VM_HOST_ROOT");
        qputenv("PLASMA_VM_HOST_ROOT", root.path().toLocal8Bit());
        const auto restore = qScopeGuard([&usual] {
            qputenv("PLASMA_VM_HOST_ROOT", usual);
        });
        const Result<QString> folder = makeVm(u"advanced"_s);
        QVERIFY(folder.has_value());
        const VmConfig plain = VmStore::load(*folder).value();
        SettingsDialog dialog(known(*folder), false, {});
        QSignalSpy saved(&dialog, &SettingsDialog::saved);
        dialog.show();
        visitPages(dialog);
        QCOMPARE(dialog.config(), plain);
        // Text that cannot be read is not lost without a word when nothing else changed.
        for (const auto &[field, text] : {std::pair{u"otherfunctions"_s, u"avx2=maybe"_s}, std::pair{u"hostcpus"_s, u"5-1"_s}}) {
            auto *edit = dialog.findChild<QLineEdit *>(field);
            QTest::keyClicks(edit, text);
            dialog.accept();
            QVERIFY(dialog.isVisible());
            QVERIFY(!dialog.findChild<KMessageWidget *>(u"message"_s)->isHidden());
            edit->clear();
            Q_EMIT edit->textEdited(QString());
        }
        QCOMPARE(dialog.config(), plain);
        const auto choose = [&dialog](const QString &name, int value) {
            auto *list = dialog.findChild<QComboBox *>(name);
            list->setCurrentIndex(list->findData(value));
            Q_EMIT list->activated(list->currentIndex());
        };
        const auto type = [&dialog](const QString &name, const QString &text) {
            auto *field = dialog.findChild<QLineEdit *>(name);
            field->clear();
            QTest::keyClicks(field, text);
        };
        showPageWith(dialog, u"otherfunctions"_s, u"settings-advanced"_s);
        const auto *functionNote = dialog.findChild<QLabel *>(u"functionnote"_s);
        const auto *cpuNote = dialog.findChild<QLabel *>(u"cpunote"_s);
        QVERIFY(functionNote->isHidden());
        QVERIFY2(cpuNote->text().contains(u"0-5"_s) && cpuNote->text().contains(u"0-3"_s), qPrintable(cpuNote->text()));

        // Scrolling over a list or the number does not change it.
        auto *list = dialog.findChild<QComboBox *>(u"function-aes"_s);
        auto *limit = dialog.findChild<QDoubleSpinBox *>(u"limit"_s);
        const double before = limit->value();
        dialog.findChild<QLineEdit *>(u"otherfunctions"_s)->setFocus();
        for (QWidget *widget : {static_cast<QWidget *>(list), static_cast<QWidget *>(limit)}) {
            QWheelEvent wheel(QPointF(5, 5), widget->mapToGlobal(QPointF(5, 5)), {}, {0, -120}, Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(widget, &wheel);
        }
        QVERIFY(list->currentIndex() == 0 && limit->value() == before);

        choose(u"function-vmx"_s, 2);
        choose(u"function-pcid"_s, 1);
        type(u"otherfunctions"_s, u"avx2=maybe"_s);
        QVERIFY(functionNote->text().contains(u"pcid"_s) && functionNote->text().contains(u"aes=on"_s));
        dialog.accept();
        auto *message = dialog.findChild<KMessageWidget *>(u"message"_s);
        QTRY_VERIFY(!message->isHidden());
        QCOMPARE(saved.size(), 0);
        type(u"otherfunctions"_s, u"avx2=off"_s);
        type(u"hostcpus"_s, u"5-1"_s);
        dialog.accept();
        QCOMPARE(saved.size(), 0);
        type(u"hostcpus"_s, u"1-2,9"_s);
        QVERIFY(cpuNote->text().contains(u"9"_s));
        dialog.findChild<QCheckBox *>(u"limited"_s)->click();
        QVERIFY(limit->isEnabled());
        limit->setValue(1.5);
        choose(u"iommu"_s, static_cast<int>(Iommu::Virtio));
        choose(u"watchdog"_s, static_cast<int>(WatchdogAction::Pause));
        dialog.findChild<QCheckBox *>(u"generationid"_s)->click();
        const auto *warning = dialog.findChild<KMessageWidget *>(u"hardwarewarning"_s);
        QVERIFY(warning->isHidden());
        type(u"smbios-serial"_s, u"S/N 1"_s);
        type(u"smbios-board-product"_s, u"Board"_s);
        dialog.findChild<QPlainTextEdit *>(u"smbios-texts"_s)->setPlainText(u"one\n\ntwo"_s);
        // ADV-13: one by one only next to the usual ones.
        auto *crash = dialog.findChild<QCheckBox *>(u"hv-crash"_s);
        QVERIFY(!crash->isEnabled() && crash->toolTip().contains(u"Processors and Memory"_s));
        dialog.findChild<QCheckBox *>(u"hyperv"_s)->setChecked(true);
        QVERIFY(crash->isEnabled());
        crash->click();
        dialog.findChild<QCheckBox *>(u"parallelport"_s)->click();
        QVERIFY(dialog.findChild<QPushButton *>(u"showprinted"_s)->isHidden());
        dialog.findChild<QScrollArea *>(u"advanced"_s)->ensureWidgetVisible(crash);
        showPageWith(dialog, u"hv-crash"_s, u"settings-advanced-hyperv"_s);
        dialog.findChild<QScrollArea *>(u"advanced"_s)->ensureWidgetVisible(dialog.findChild<QWidget *>(u"smbios-texts"_s));
        showPageWith(dialog, u"smbios-texts"_s, u"settings-advanced-smbios"_s);
        showPageWith(dialog, u"parallelport"_s, u"settings-ports"_s);
        QVERIFY(warning->text().contains(u"activation"_s));
        showPageWith(dialog, u"otherfunctions"_s, u"settings-advanced-filled"_s);
        QCOMPARE(dialog.config().machine.generationId, dialog.config().machine.generationId);
        dialog.accept();
        QTRY_COMPARE(saved.size(), 1);
        const VmConfig config = VmStore::load(*folder).value();
        QCOMPARE(config.cpu.features, (QList<CpuFeature>{{u"vmx"_s, false}, {u"pcid"_s, true}, {u"avx2"_s, false}}));
        QCOMPARE(config.hostShare, (HostShareConfig{150, {1, 2, 9}}));
        QVERIFY(config.machine.iommu == Iommu::Virtio && config.machine.generationId);
        QCOMPARE(config.watchdog, (WatchdogConfig{true, WatchdogAction::Pause, {}}));
        QCOMPARE(config.smbios.serial, u"S/N 1"_s);
        QCOMPARE(config.smbios.board.product, u"Board"_s);
        QCOMPARE(config.smbios.texts, (QStringList{u"one"_s, u"two"_s}));
        QCOMPARE(config.cpu.hypervFunctions, QStringList{u"hv-crash"_s});
        QVERIFY(config.parallelPort);

        // What was saved is shown again, and opening it is no change.
        SettingsDialog again(known(*folder), false, {});
        again.show();
        visitPages(again);
        QCOMPARE(again.config(), config);
    }

    // SER-13.
    // USB-1, USB-2, USB-6, with an invented computer (TST-31).
    void usbPage()
    {
        const TestSupport::InventedHost host(qEnvironmentVariable("PLASMA_VM_HOST_ROOT"));
        host.addUsb(u"1-2"_s, {{u"manufacturer"_s, "Maker"}, {u"product"_s, "Stick & more"}, {u"serial"_s, "A1"}});
        const auto unplug = qScopeGuard([&host] {
            host.removeUsb(u"1-2"_s);
            host.removeUsb(u"1-3"_s);
        });
        const Result<QString> folder = makeVm(u"usbpage"_s);
        QVERIFY(folder.has_value());
        SettingsDialog dialog(known(*folder), false, {});
        dialog.show();
        visitPages(dialog);
        auto *page = dialog.findChild<UsbDevicesEdit *>();
        auto *list = page->findChild<QTreeWidget *>(u"usbdevices"_s);
        auto *button = page->findChild<QPushButton *>(u"addusb"_s);
        auto *match = page->findChild<QComboBox *>(u"usbmatch"_s);
        QVERIFY(list != nullptr && button != nullptr && match != nullptr);
        Q_EMIT button->menu()->aboutToShow();
        QCOMPARE(button->menu()->actions().size(), 1);
        QVERIFY(button->menu()->actions().at(0)->text().contains(u"Stick && more"_s));
        button->menu()->actions().at(0)->trigger();
        QCOMPARE(list->topLevelItemCount(), 1);
        QCOMPARE(dialog.config().usbDevices.at(0).serial, u"A1"_s);
        QVERIFY(dialog.config().check().has_value());
        Q_EMIT button->menu()->aboutToShow();
        QVERIFY(!button->menu()->actions().at(0)->isEnabled());

        match->setCurrentIndex(1);
        QVERIFY(dialog.config().usbDevices.at(0).match == UsbMatch::Port);
        QCOMPARE(dialog.config().usbDevices.at(0).port, u"1-2"_s);
        QCOMPARE(dialog.config().usbDevices.at(0).id, u"usbdev0"_s);

        // A keyboard is asked about. The list follows what is plugged in.
        host.addUsb(u"1-3"_s,
                    {{u"product"_s, "Keys"},
                     {u"idProduct"_s, "0002"},
                     {u"1.0/bInterfaceClass"_s, "03"},
                     {u"1.0/bInterfaceSubClass"_s, "01"},
                     {u"1.0/bInterfaceProtocol"_s, "01"}});
        Q_EMIT button->menu()->aboutToShow();
        button->menu()->actions().at(0)->trigger();
        QCOMPARE(list->topLevelItemCount(), 1);
        auto *question = page->findChild<KMessageDialog *>();
        QVERIFY(question != nullptr);
        question->done(KMessageDialog::PrimaryAction);
        QCOMPARE(list->topLevelItemCount(), 2);
        host.removeUsb(u"1-3"_s);
        showPageWith(dialog, u"usbdevices"_s, u"settings-usb"_s);
        QTRY_COMPARE_WITH_TIMEOUT(list->topLevelItem(1)->text(2), u"Not plugged in"_s, 6000);
        list->setCurrentItem(list->topLevelItem(1));
        QVERIFY(!match->isEnabled());
        page->findChild<QPushButton *>(u"removeusb"_s)->click();
        QCOMPARE(dialog.config().usbDevices.size(), 1);
        dialog.accept();
        QTRY_VERIFY(VmStore::load(*folder)->usbDevices.size() == 1);
        // Chosen here, so nothing is asked at the start.
        QVERIFY(LocalAccess::open(*folder, *VmStore::load(*folder)).isEmpty());
    }

    // SHR-1, SHR-7, SHR-8.
    void foldersPage()
    {
        const Result<QString> folder = makeVm(u"folderspage"_s);
        QVERIFY(folder.has_value());
        const QTemporaryDir shared;
        SettingsDialog dialog(known(*folder), false, {});
        dialog.show();
        visitPages(dialog);
        auto *page = dialog.findChild<SharedFoldersEdit *>();
        auto *box = page->findChild<QGroupBox *>(u"folderbox"_s);
        QVERIFY(box->isHidden());
        page->chooseFolder(shared.path());
        QTRY_COMPARE(dialog.config().sharedFolders.size(), 1);
        QVERIFY(!box->isHidden());
        QVERIFY(dialog.config().check().has_value());
        auto *name = page->findChild<QLineEdit *>(u"foldername"_s);
        auto *help = page->findChild<QLabel *>(u"folderhelp"_s);
        name->clear();
        QTest::keyClicks(name, u"work"_s);
        QVERIFY2(help->text().contains(u"mount -t virtiofs work"_s), qPrintable(help->text()));
        showPageWith(dialog, u"folders"_s, u"settings-folders"_s);
        page->findChild<QCheckBox *>(u"folderreadonly"_s)->click();
        QCOMPARE(dialog.config().sharedFolders.at(0).name, u"work"_s);
        QVERIFY(dialog.config().sharedFolders.at(0).readOnly);
        auto *way = page->findChild<QComboBox *>(u"folderway"_s);
        way->setCurrentIndex(way->findData(static_cast<int>(ShareWay::NineP)));
        QVERIFY(dialog.config().sharedFolders.at(0).way == ShareWay::NineP);
        QVERIFY(help->text().contains(u"9p"_s));
        QTest::keyClicks(name, u"/<b>"_s);
        QVERIFY(!help->text().contains(u"<b>"_s) && !dialog.config().check().has_value());
        // The home folder is asked about.
        page->chooseFolder(QDir::homePath());
        QTRY_VERIFY(page->findChild<KMessageDialog *>() != nullptr);
        page->findChild<KMessageDialog *>()->done(KMessageDialog::Cancel);
        QCOMPARE(dialog.config().sharedFolders.size(), 1);
        // So is the folder of a VM itself, and a part of it.
        const Inventory inventory = *Inventory::load();
        QVERIFY(!SharedFolders::question(*folder, inventory).isEmpty());
        QVERIFY(!SharedFolders::question(*folder + u"/disks"_s, inventory).isEmpty());
        QVERIFY(SharedFolders::question(shared.path(), inventory).isEmpty());
        page->findChild<QPushButton *>(u"removefolder"_s)->click();
        QVERIFY(dialog.config().sharedFolders.isEmpty());
        QVERIFY(box->isHidden());
    }

    // PHY-1, PHY-3, PHY-7.
    void physicalDiskChoice()
    {
        const TestSupport::InventedHost host(qEnvironmentVariable("PLASMA_VM_HOST_ROOT"));
        host.addDisk(u"sda"_s, "8:0", u"pci/ata1"_s, 1LL << 40, "ID_SERIAL_SHORT=1\nDEVLINKS=/dev/disk/by-id/ata-Used_1\n");
        host.addDisk(u"sdb"_s, "8:16", u"pci/ata2"_s, 1LL << 30, "ID_SERIAL_SHORT=2\nDEVLINKS=/dev/disk/by-id/ata-Free_2\n");
        host.mount("8:0", "/dev/sda", "/data");
        const Result<QString> folder = makeVm(u"physicalchoice"_s);
        QVERIFY(folder.has_value());
        SettingsDialog dialog(known(*folder), false, {});
        dialog.show();
        visitPages(dialog);
        const qsizetype before = dialog.config().disks.size();
        dialog.findChild<QAction *>(u"addphysical"_s)->trigger();
        QPointer<PhysicalDiskDialog> choice = dialog.findChild<PhysicalDiskDialog *>();
        QVERIFY(choice != nullptr);
        auto *list = choice->findChild<QTreeWidget *>(u"physicaldisks"_s);
        auto *use = choice->findChild<QPushButton *>(u"usedisk"_s);
        QCOMPARE(list->topLevelItemCount(), 2);
        QVERIFY(!use->isEnabled());
        QVERIFY(!list->topLevelItem(0)->flags().testFlag(Qt::ItemIsSelectable));
        list->setCurrentItem(list->topLevelItem(1));
        QVERIFY(use->isEnabled());
        const auto *consequence = choice->findChild<KMessageWidget *>(u"consequence"_s);
        QVERIFY2(consequence->text().contains(u"erase"_s), qPrintable(consequence->text()));
        picture(*choice, u"physical-disk"_s);
        choice->findChild<QCheckBox *>(u"physicalreadonly"_s)->click();
        QVERIFY(!consequence->text().contains(u"erase"_s));
        use->click();
        QTRY_COMPARE(dialog.config().disks.size(), before + 1);
        const DiskConfig disk = dialog.config().disks.constLast();
        QVERIFY(disk.physical.has_value() && disk.readOnly);
        QCOMPARE(disk.file, u"/dev/disk/by-id/ata-Free_2"_s);
        auto *drives = dialog.findChild<QTreeWidget *>(u"drives"_s);
        const QList<QTreeWidgetItem *> items = drives->findItems(u"Physical disk ata-Free_2"_s, Qt::MatchStartsWith, 2);
        QCOMPARE(items.size(), 1);
        drives->setCurrentItem(items.constFirst());
        QVERIFY(!dialog.findChild<QPushButton *>(u"grow"_s)->isEnabled());
        showPageWith(dialog, u"drives"_s, u"settings-physical"_s);
        // PHY-7: writable only after the question.
        auto *writeProtected = dialog.findChild<QCheckBox *>(u"writeprotected"_s);
        writeProtected->click();
        QVERIFY(writeProtected->isChecked() && dialog.config().disks.constLast().readOnly);
        dialog.findChild<KMessageDialog *>()->done(KMessageDialog::PrimaryAction);
        QTRY_VERIFY(!dialog.config().disks.constLast().readOnly);
        QVERIFY(!writeProtected->isChecked());
    }

    // USB-4, USB-7: the menu of a running VM; and CFG-36.
    void usbMenu()
    {
        const TestSupport::InventedHost host(qEnvironmentVariable("PLASMA_VM_HOST_ROOT"));
        host.addUsb(u"1-2"_s, {{u"product"_s, "Free"}});
        const auto unplug = qScopeGuard([&host] {
            host.removeUsb(u"1-2"_s);
        });
        VmState state = VmState::Running;
        VmMonitor monitor([&state] {
            VmSnapshot snapshot;
            VmEntry entry = invented(u"one"_s, state);
            entry.vm.config->sharedFolders.append(SharedFolderConfig{u"share0"_s, u"x"_s, u"/nonexistent"_s, false, ShareWay::NineP, {}});
            snapshot.entries.append(entry);
            return snapshot;
        });
        MainWindow window(&monitor);
        monitor.start();
        auto *menu = qobject_cast<KActionMenu *>(window.actionCollection()->action(u"vm_usb"_s));
        QVERIFY(menu != nullptr);
        QTRY_VERIFY(menu->isEnabled());
        Q_EMIT menu->menu()->aboutToShow();
        QCOMPARE(menu->menu()->actions().size(), 1);
        QVERIFY(menu->menu()->actions().at(0)->isEnabled() && !menu->menu()->actions().at(0)->isChecked());
        state = VmState::Stopped;
        monitor.refresh();
        QTRY_VERIFY(!menu->isEnabled());

        // It names a folder that nobody agreed to here.
        window.actionCollection()->action(u"vm_start"_s)->trigger();
        QTRY_VERIFY(window.findChild<KMessageDialog *>() != nullptr);
        auto *question = window.findChild<KMessageDialog *>();
        question->done(KMessageDialog::Cancel);
    }

    // NET-28 to NET-30: the menu, the dialog, and the signs that a capture runs.
    void captureMenu()
    {
        VmEntry entry = invented(u"one"_s, VmState::Running);
        const QString nic = entry.vm.config->nics.constFirst().id;
        entry.status->captures.append(Capture::State{nic, u"/a/net0.pcap"_s, Capture::DefaultBytes, QDateTime::currentDateTime()});
        const Result<QString> runtimeDir = Paths::runtimeDir(entry.vm.config->uuid);
        QVERIFY(runtimeDir && QDir().mkpath(*runtimeDir));
        const auto clean = qScopeGuard([&runtimeDir] {
            QDir(*runtimeDir).removeRecursively();
        });
        QVERIFY((RunningConfig{*entry.vm.config, {}}.save(*runtimeDir)).has_value());
        VmMonitor monitor([&entry] {
            VmSnapshot snapshot;
            snapshot.entries.append(entry);
            return snapshot;
        });
        MainWindow window(&monitor);
        window.show();
        monitor.start();
        auto *menu = qobject_cast<KActionMenu *>(window.actionCollection()->action(u"vm_capture"_s));
        QVERIFY(menu != nullptr);
        QTRY_VERIFY(menu->isEnabled());
        Q_EMIT menu->menu()->aboutToShow();
        QVERIFY(menu->menu()->actions().at(0)->isChecked());
        QVERIFY(window.findChild<QPushButton *>(QString(u"open-capture-"_s + nic)) != nullptr);
        const auto *list = window.findChild<QTreeView *>();
        QVERIFY(list->model()->index(0, 0).data().toString().contains(i18n("captured")));

        entry.status->captures[0].ended = u"Full."_s;
        monitor.refresh();
        QTRY_VERIFY(!list->model()->index(0, 0).data().toString().contains(i18n("captured")));
        Q_EMIT menu->menu()->aboutToShow();
        QAction *start = menu->menu()->actions().at(0);
        QVERIFY(!start->isChecked() && start->isEnabled());
        start->trigger();
        auto *dialog = window.findChild<CaptureDialog *>();
        QVERIFY(dialog != nullptr);
        QCOMPARE(dialog->maxBytes(), Capture::DefaultBytes);
        QVERIFY(dialog->file().startsWith(entry.vm.folder));
        const auto *buttons = dialog->findChild<QDialogButtonBox *>();
        picture(window, u"capture-window"_s);
        picture(*dialog, u"capture"_s);
        dialog->findChild<QLineEdit *>(u"capturefile"_s)->setText(u"net0.pcap"_s);
        QVERIFY(!buttons->button(QDialogButtonBox::Ok)->isEnabled());
        dialog->reject();
    }

    // COPY-1, COPY-4, COPY-5: the dialog for a clone.
    void cloneDialog()
    {
        VmEntry entry = invented(u"one"_s, VmState::Stopped);
        VmMonitor monitor([&entry] {
            VmSnapshot snapshot;
            snapshot.entries.append(entry);
            return snapshot;
        });
        MainWindow window(&monitor);
        monitor.start();
        QAction *action = window.actionCollection()->action(u"vm_clone"_s);
        QTRY_VERIFY(action->isEnabled());
        action->trigger();
        QTRY_VERIFY(window.findChild<CloneDialog *>() != nullptr);
        window.findChild<CloneDialog *>()->reject();

        VmCopy::ClonePreview preview;
        preview.shared = {u"Read the folder /srv/music"_s};
        preview.leftOut = {u"The forwarded port tcp:127.0.0.1:2222:22"_s};
        preview.hasTpm = true;
        const QTemporaryDir location;
        KnownVm vm = entry.vm;
        vm.folder = location.filePath(u"one"_s);
        CloneDialog dialog(vm, preview, {u"one"_s, u"ONE-clone"_s});
        dialog.show();
        picture(dialog, u"clone"_s);
        QCOMPARE(dialog.request().name, u"one-clone-2"_s);
        QCOMPARE(dialog.request().location, location.path());
        QVERIFY(!dialog.request().linked);
        const QPushButton *ok = dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
        QVERIFY(ok->isEnabled());
        auto *name = dialog.findChild<QLineEdit *>(u"clonename"_s);
        for (const QString &bad : {QString(), u"a b"_s, u"One"_s}) {
            name->setText(bad);
            QVERIFY(!ok->isEnabled());
        }
        name->setText(u"fresh"_s);
        QVERIFY(ok->isEnabled());
        dialog.findChild<QRadioButton *>(u"clonelinked"_s)->click();
        QVERIFY(dialog.request().linked);
        dialog.reject();

        preview.linkObstacle = u"It has snapshots."_s;
        CloneDialog blocked(vm, preview, {});
        QVERIFY(!blocked.findChild<QRadioButton *>(u"clonelinked"_s)->isEnabled());
    }

    // TPL-1, TPL-2, TPL-5.
    void templates()
    {
        VmEntry entry = invented(u"base"_s, VmState::Stopped);
        entry.vm.config->isTemplate = true;
        entry.vm.config->os = u"debian13"_s;
        VmEntry usual = invented(u"usual"_s, VmState::Stopped);
        usual.vm.config->os = u"debian13"_s;
        VmMonitor monitor([&entry, &usual] {
            VmSnapshot snapshot;
            snapshot.entries = {entry, usual};
            return snapshot;
        });
        MainWindow window(&monitor);
        window.show();
        monitor.start();
        const auto action = [&window](const QString &name) {
            return window.actionCollection()->action(name);
        };
        auto *list = window.findChild<QTreeView *>();
        QVERIFY(list != nullptr);
        QTRY_COMPARE(list->model()->rowCount(), 2);
        // After what can be started, although its name comes first.
        const QModelIndex last = list->model()->index(1, 0);
        QCOMPARE(last.data(VmListModel::PathRole).toString(), entry.vm.folder);
        QVERIFY2(last.data(Qt::DisplayRole).toString().contains(u"Template"_s), qPrintable(last.data(Qt::DisplayRole).toString()));

        list->setCurrentIndex(list->model()->index(0, 0));
        QTRY_VERIFY(action(u"vm_start"_s)->isEnabled());
        QVERIFY(action(u"vm_clone"_s)->isVisible() && action(u"vm_make_template"_s)->isEnabled());
        QVERIFY(action(u"vm_start_throwaway"_s)->isEnabled());
        QVERIFY(!action(u"vm_from_template"_s)->isVisible() && !action(u"vm_undo_template"_s)->isVisible());
        action(u"vm_make_template"_s)->trigger();
        QTRY_VERIFY(window.findChild<QDialog *>(u"maketemplate"_s) != nullptr);
        auto *make = window.findChild<QDialog *>(u"maketemplate"_s);
        QString said;
        const QList<QLabel *> labels = make->findChildren<QLabel *>();
        for (const QLabel *label : labels) {
            said += label->text();
        }
        QVERIFY(said.contains(u"machine-id"_s) && said.contains(u"ssh_host"_s));
        picture(*make, u"template-make"_s);
        make->reject();

        // TPL-6: a running one is offered what can be done in it.
        usual.status->state = VmState::Running;
        monitor.refresh();
        QTRY_VERIFY(!action(u"vm_start"_s)->isEnabled());
        QVERIFY(!action(u"vm_make_template"_s)->isEnabled());
        QVERIFY(!action(u"vm_start_throwaway"_s)->isEnabled());
        // THR-3.
        usual.status->throwaway = true;
        monitor.refresh();
        QTRY_VERIFY(list->model()->index(0, 0).data(Qt::DisplayRole).toString().contains(u"keeps nothing"_s));
        usual.status->throwaway = false;
        usual.vm.config->agents.qemu = true;
        usual.vm.config->os = u"win11"_s;
        monitor.refresh();
        QTRY_VERIFY(action(u"vm_make_template"_s)->isEnabled());
        QTRY_VERIFY(window.findChild<QDialog *>(u"maketemplate"_s) == nullptr);
        action(u"vm_make_template"_s)->trigger();
        QTRY_VERIFY(window.findChild<QDialog *>(u"maketemplate"_s) != nullptr);
        auto *prepare = window.findChild<QDialog *>(u"maketemplate"_s);
        const QPushButton *ok = prepare->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
        QVERIFY(ok->isEnabled() && ok->text().contains(u"sysprep"_s));
        picture(*prepare, u"template-sysprep"_s);
        prepare->reject();

        list->setCurrentIndex(last);
        QTRY_VERIFY(action(u"vm_from_template"_s)->isEnabled());
        QVERIFY(!action(u"vm_start"_s)->isEnabled());
        QVERIFY(action(u"vm_undo_template"_s)->isEnabled());
        QVERIFY(!action(u"vm_clone"_s)->isVisible() && !action(u"vm_make_template"_s)->isVisible());
        picture(window, u"template-window"_s);

        SettingsDialog settings(entry.vm, false, {});
        settings.show();
        QVERIFY(settings.findChild<QWidget *>(u"template"_s) != nullptr);
        QVERIFY(settings.button(QDialogButtonBox::Ok) == nullptr);
        visitPages(settings);
        QVERIFY(settings.findChild<SizeEdit *>(u"memory"_s) != nullptr);
        QVERIFY(!settings.findChild<SizeEdit *>(u"memory"_s)->isEnabled());
        const auto *pages = qobject_cast<KPageWidgetModel *>(settings.findChild<KPageWidget *>()->model());
        QCOMPARE(pages->rowCount(), 14);
        for (int row = 0; row < pages->rowCount(); ++row) {
            const KPageWidgetItem *page = pages->item(pages->index(row, 0));
            QVERIFY2(!page->widget()->isEnabled(), qPrintable(page->name()));
        }
        picture(settings, u"template-settings"_s);

        const QTemporaryDir location;
        KnownVm vm = entry.vm;
        vm.folder = location.filePath(u"base"_s);
        CloneDialog dialog(vm, {}, {u"base"_s, u"base-vm"_s});
        dialog.show();
        QCOMPARE(dialog.request().name, u"base-vm-2"_s);
        QVERIFY(dialog.request().linked);
        QCOMPARE(dialog.request().memoryMiB, std::optional<qint64>(vm.config->memory.sizeMiB));
        QCOMPARE(dialog.request().cores, std::optional<int>(vm.config->cpu.cores));
        QVERIFY(dialog.request().nicLink == VmManager::linkOf(vm.config->nics.constFirst()));
        dialog.findChild<SizeEdit *>(u"clonememory"_s)->setBytes(3072 * MiB);
        dialog.findChild<QCheckBox *>(u"clonecomplete"_s)->click();
        QCOMPARE(dialog.request().memoryMiB, std::optional<qint64>(3072));
        QVERIFY(!dialog.request().linked);
        QTest::qWait(50);
        picture(dialog, u"template-new"_s);

        VmCopy::ClonePreview preview;
        preview.linkObstacle = u"It has snapshots."_s;
        const CloneDialog blocked(vm, preview, {});
        QVERIFY(!blocked.request().linked && !blocked.findChild<QCheckBox *>(u"clonecomplete"_s)->isEnabled());
    }

    // USE-4.
    // USE-5.
    void usageGraphs()
    {
        UsageView view;
        QVERIFY(!view.isVisible() && !view.isMeasuring());
        view.setVm(QUuid::createUuid(), 4, 4096 * MiB, nullptr);
        QVERIFY(view.isVisible() && view.isMeasuring());
        const auto *network = view.findChild<UsageGraph *>(u"usage-network"_s);
        const auto *processor = view.findChild<UsageGraph *>(u"usage-processor"_s);
        const auto *disk = view.findChild<UsageGraph *>(u"usage-disk"_s);
        const auto *note = view.findChild<QLabel *>(u"usage-note"_s);

        Usage::Counters counters;
        counters.memoryBytes = 1536 * MiB;
        counters.network.insert(u"net0"_s, {});
        counters.disk = Usage::Traffic{};
        view.addCounters(counters);
        QCOMPARE(processor->accessibleDescription(), u"Measuring…"_s);
        // Six minutes, of which the oldest is not kept, with a pause of half a minute.
        for (int i = 0; i < 180; ++i) {
            counters.atMs += i == 120 ? 30'000 : UsageView::IntervalMs;
            counters.cpuMicroseconds += (i % 60 < 30 ? 2 : 6) * qint64{1'000'000};
            counters.memoryBytes += 4 * MiB;
            counters.network[u"net0"_s].in += (i % 40) * MiB / 4;
            counters.network[u"net0"_s].out += (i % 25) * MiB / 10;
            counters.disk->in += i % 50 < 10 ? 60 * MiB : 0;
            counters.disk->out += i % 30 < 4 ? 25 * MiB : 0;
            view.addCounters(counters);
        }
        QCOMPARE(processor->accessibleDescription(), u"75%"_s);
        QVERIFY(disk->accessibleDescription().startsWith(u"Read 0"_s));
        QVERIFY(network->accessibleDescription().contains(u"MiB/s"_s));
        QVERIFY(!note->isVisible());
        view.resize(view.sizeHint());
        picture(view, u"usage"_s);
        QTest::mouseMove(view.findChild<UsageGraph *>(u"usage-disk"_s), QPoint(120, disk->height() - 10));
        picture(view, u"usage-pointer"_s);
        QPalette dark;
        dark.setColor(QPalette::Window, QColor(0x20, 0x23, 0x26));
        dark.setColor(QPalette::Base, QColor(0x14, 0x16, 0x18));
        dark.setColor(QPalette::WindowText, QColor(0xfc, 0xfc, 0xfc));
        dark.setColor(QPalette::Text, QColor(0xfc, 0xfc, 0xfc));
        view.setPalette(dark);
        picture(view, u"usage-dark"_s);
        view.setPalette({});

        // A card on NAT beside the one that is measured, and then alone.
        counters.atMs += UsageView::IntervalMs;
        counters.uncountedCards = true;
        view.addCounters(counters);
        QVERIFY(note->isVisible());
        view.setVm(QUuid::createUuid(), 1, 512 * MiB, nullptr);
        counters.network.clear();
        view.addCounters(counters);
        QCOMPARE(network->accessibleDescription(), u"Not measured with NAT"_s);
        QVERIFY(!note->isVisible());
        picture(view, u"usage-empty"_s);
        counters.uncountedCards = false;
        view.addCounters(counters);
        QCOMPARE(network->accessibleDescription(), u"No network card to measure"_s);

        // It costs nothing when nobody sees it.
        view.hide();
        QVERIFY(!view.isMeasuring());
        view.show();
        QVERIFY(view.isMeasuring());
        view.setVm({}, 1, 0, nullptr);
        QVERIFY(!view.isVisible() && !view.isMeasuring());
    }

    // ORD-1.
    void orderOfAGroup()
    {
        VmEntry one = invented(u"one"_s, VmState::Stopped);
        const VmEntry two = invented(u"two"_s, VmState::Stopped);
        const VmEntry three = invented(u"three"_s, VmState::Stopped);
        one.vm.config->agents.qemu = true;
        Groups groups;
        for (const VmEntry &entry : {std::cref(one), std::cref(two), std::cref(three)}) {
            QVERIFY(groups.assign(entry.vm.config->uuid, u"Lab"_s).has_value());
        }
        QVERIFY(groups.setStep(two.vm.config->uuid, GroupStep{0, 45, false}).has_value());
        GroupOrderDialog dialog(u"Lab"_s, {one.vm, two.vm, three.vm}, groups, nullptr);
        dialog.show();
        auto *table = dialog.findChild<QTableWidget *>(u"order"_s);
        QCOMPARE(table->rowCount(), 3);
        const auto wait = [&dialog](int row) {
            return dialog.findChild<QComboBox *>(u"wait%1"_s.arg(row));
        };
        QCOMPARE(wait(0)->count(), 3);
        QCOMPARE(wait(1)->count(), 2);
        QCOMPARE(wait(1)->currentIndex(), 1);
        QCOMPARE(dialog.findChild<QSpinBox *>(u"time1"_s)->value(), 45);
        QVERIFY(!dialog.findChild<QSpinBox *>(u"time0"_s)->isEnabled());
        wait(0)->setCurrentIndex(2);
        table->setCurrentCell(0, 0);
        QVERIFY(!dialog.findChild<QPushButton *>(u"up"_s)->isEnabled());
        dialog.findChild<QPushButton *>(u"down"_s)->click();
        dialog.findChild<QPushButton *>(u"down"_s)->click();
        QCOMPARE(table->currentRow(), 2);
        QVERIFY(!dialog.findChild<QPushButton *>(u"down"_s)->isEnabled());
        picture(dialog, u"group-order"_s);
        QVERIFY(dialog.apply(groups).has_value());
        QCOMPARE(groups.stepOf(two.vm.config->uuid), (GroupStep{1, 45, false}));
        QCOMPARE(groups.stepOf(three.vm.config->uuid), (GroupStep{2, 0, false}));
        QCOMPARE(groups.stepOf(one.vm.config->uuid), (GroupStep{3, 0, true}));
        QCOMPARE(GroupOrder::members(groups, u"Lab"_s, {one.vm, two.vm, three.vm}).at(0).config->name, u"two"_s);
        dialog.findChild<QPushButton *>(u"noorder"_s)->click();
        QCOMPARE(dialog.result(), static_cast<int>(QDialog::Accepted));
        QVERIFY(dialog.apply(groups).has_value());
        QVERIFY(!groups.hasOrder(u"Lab"_s));
    }

    void groupsInTheList()
    {
        VmEntry one = invented(u"one"_s, VmState::Running);
        VmEntry two = invented(u"two"_s, VmState::Stopped);
        const VmEntry three = invented(u"three"_s, VmState::Stopped);
        Groups groups;
        QVERIFY(groups.assign(one.vm.config->uuid, u"Lab"_s).has_value());
        QVERIFY(groups.assign(two.vm.config->uuid, u"Lab"_s).has_value());
        QVERIFY(groups.assign(QUuid::createUuid(), u"Only on another drive"_s).has_value());
        VmMonitor monitor([&] {
            VmSnapshot snapshot;
            snapshot.entries = {one, two, three};
            snapshot.groups = groups;
            return snapshot;
        });
        MainWindow window(&monitor);
        window.show();
        monitor.start();
        QTRY_VERIFY(monitor.isLoaded());
        auto *list = window.findChild<QTreeView *>(u"vmlist"_s);
        const QAbstractItemModel *model = list->model();
        QCOMPARE(model->rowCount(), 2);
        const QModelIndex lab = model->index(0, 0);
        QCOMPARE(model->rowCount(lab), 2);
        QVERIFY(lab.data().toString().startsWith(u"Lab\n1 of 2"_s));
        QVERIFY(model->index(1, 0).data().toString().startsWith(u"three\n"_s));
        QCOMPARE(model->index(1, 0, lab).parent(), lab);
        QVERIFY(list->isExpanded(lab));
        picture(window, u"groups"_s);

        // A group can start and shut down, but it has no settings.
        list->setCurrentIndex(lab);
        QCOMPARE(enabledActions(window), (QStringList{u"group"_s, u"import"_s, u"new"_s, u"rename"_s, u"shutdown"_s, u"start"_s}));
        QCOMPARE(window.selectedFolder(), VmListModel::groupPath(u"Lab"_s));
        QCoreApplication::processEvents();
        QVERIFY(window.findChild<OverviewPage *>()->findChildren<QLabel *>().size() >= 5);
        picture(window, u"group"_s);
        auto *menu = qobject_cast<KActionMenu *>(window.actionCollection()->action(u"vm_group"_s));
        Q_EMIT menu->menu()->aboutToShow();
        QCOMPARE(menu->menu()->actions().size(), 4);

        // A closed group stays closed when something changes, and after a new list.
        list->setExpanded(lab, false);
        two.status->state = VmState::Running;
        monitor.refresh();
        QTRY_VERIFY(model->index(0, 0).data().toString().startsWith(u"Lab\n2 of 2"_s));
        QVERIFY(!list->isExpanded(model->index(0, 0)));
        QVERIFY(groups.assign(three.vm.config->uuid, u"Able"_s).has_value());
        monitor.refresh();
        QTRY_COMPARE(model->index(0, 0).data().toString().section(u'\n', 0, 0), u"Able"_s);
        QVERIFY(list->isExpanded(model->index(0, 0)) && !list->isExpanded(model->index(1, 0)));
        QCOMPARE(window.selectedFolder(), VmListModel::groupPath(u"Lab"_s));
        list->setExpanded(model->index(1, 0), true);

        window.selectVm(two.vm.folder);
        QCOMPARE(window.selectedFolder(), two.vm.folder);
        Q_EMIT menu->menu()->aboutToShow();
        const QList<QAction *> choices = menu->menu()->actions();
        QCOMPARE(choices.at(2)->text().remove(u'&'), u"Lab"_s);
        QVERIFY(choices.at(2)->isChecked() && !choices.at(0)->isChecked());
    }

    // USE-1 to USE-3.
    void diskFilesDialog()
    {
        constexpr qint64 GiB = 1024LL * 1024 * 1024;
        const QList<DiskFilesDialog::Row> rows{
            {u"disk0"_s, {u"/home/user/VM/one/disks/disk0.qcow2"_s, 64 * GiB, 31 * GiB, false, {}, {}}},
            {u"disk1"_s, {u"/home/user/VM/one/disks/disk1.qcow2"_s, 20 * GiB, GiB, false, u"Linked clones need the disks."_s, {}}},
            {u"disk2"_s, {u"/dev/disk/by-id/usb-invented"_s, 0, 0, false, u"disk2 is a physical disk."_s, u"disk2 is a physical disk."_s}},
        };
        DiskFilesDialog dialog(u"one"_s, rows, u"disk0 took 40 GiB and takes 31 GiB now."_s);
        dialog.show();
        picture(dialog, u"diskfiles"_s);
        auto *list = dialog.findChild<QTreeWidget *>(u"diskfiles"_s);
        auto *compact = dialog.findChild<QPushButton *>(u"diskcompact"_s);
        const auto *move = dialog.findChild<QPushButton *>(u"diskmove"_s);
        QVERIFY(compact->isEnabled() && move->isEnabled());
        list->setCurrentItem(list->topLevelItem(1));
        QVERIFY(!compact->isEnabled() && move->isEnabled());
        QVERIFY(dialog.findChild<QLabel *>(u"disknote"_s)->text().contains("Linked"_L1));
        list->setCurrentItem(list->topLevelItem(2));
        QVERIFY(!compact->isEnabled() && !move->isEnabled());
        list->setCurrentItem(list->topLevelItem(0));
        const QSignalSpy spy(&dialog, &DiskFilesDialog::compactWanted);
        compact->click();
        QCOMPARE(spy.size(), 1);
        QCOMPARE(spy.at(0).at(0).toString(), u"disk0"_s);
        QVERIFY(!dialog.isVisible());
    }

    // COPY-7: what an import does is told first.
    void importDialog()
    {
        const QTemporaryDir location;
        VmImport::Preview preview;
        preview.name = u"debian-2"_s;
        preview.taken = {u"System: Debian 12"_s, u"2 processors and 2 GiB of memory"_s, u"Firmware: BIOS"_s, u"Disk debian.vdi on SATA"_s};
        preview.changed = {u"Network card 1: NAT instead of a bridge to eth0. Choose a bridge in the settings afterwards."_s, u"CD drives are empty"_s};
        preview.leftOut = {u"The shared folder /home/user/<b>things</b>. Add it in the settings: it works in another way in the guest."_s};
        ImportDialog dialog(u"/nowhere/debian.vbox"_s, preview, {u"debian"_s}, location.path());
        // The name of the file, without its folder.
        QVERIFY(dialog.windowTitle().contains(u"debian.vbox"_s) && !dialog.windowTitle().contains(u"nowhere"_s));
        dialog.show();
        picture(dialog, u"import"_s);
        const QPushButton *ok = dialog.findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
        QVERIFY(ok->isEnabled());
        QCOMPARE(dialog.request().file, u"/nowhere/debian.vbox"_s);
        QCOMPARE(dialog.request().name, u"debian-2"_s);
        QCOMPARE(dialog.request().location, location.path());
        for (const QString &bad : {QString(), u"a b"_s, u"Debian"_s}) {
            dialog.findChild<QLineEdit *>(u"importname"_s)->setText(bad);
            QVERIFY(!ok->isEnabled());
        }
        // A machine with a great many things still fits on the screen.
        preview.leftOut = QStringList(200, preview.leftOut.at(0));
        ImportDialog large(u"/nowhere/debian.vbox"_s, preview, {}, location.path());
        large.show();
        picture(large, u"import-large"_s);
        QVERIFY(large.height() < 700);
    }

    void serialPortChoice()
    {
        SerialTab tab;
        tab.setComponent(u"kf6/parts/no-such-part"_s);
        tab.show();
        auto *ports = tab.findChild<QComboBox *>(u"ports"_s);
        VmEntry entry = invented(u"one"_s, VmState::Running);
        tab.setVm(&entry);
        QVERIFY(ports->isHidden());
        entry = invented(u"two"_s, VmState::Running);
        entry.vm.config->serials.clear();
        for (const QString &device : {QString(), u"/dev/ttyUSB0"_s, QString()}) {
            QVERIFY(Allocator::addSerial(entry.vm.config->serials, device).has_value());
        }
        tab.setVm(&entry);
        QVERIFY(!ports->isHidden());
        QCOMPARE(ports->count(), 2);
        QCOMPARE(ports->itemData(1).toInt(), 2);
        tab.setVm(nullptr);
        QVERIFY(ports->isHidden());
    }

    // HW-12: sockets, cores and threads are kept as they were chosen, and the total follows.
    void settingsProcessors()
    {
        const Result<QString> folder = makeVm(u"sockets"_s);
        QVERIFY(folder.has_value());
        SettingsDialog dialog(known(*folder), false, {});
        QSignalSpy saved(&dialog, &SettingsDialog::saved);
        dialog.show();
        visitPages(dialog);
        for (const auto &[name, value] : {std::pair{u"sockets"_s, 2}, {u"cores"_s, 3}, {u"threads"_s, 2}}) {
            dialog.findChild<QSpinBox *>(name)->setValue(value);
        }
        dialog.findChild<QCheckBox *>(u"numa"_s)->setChecked(true);
        // PLUG-7, PLUG-8.
        auto *inUse = dialog.findChild<QSpinBox *>(u"inuse"_s);
        QVERIFY(!inUse->isEnabled());
        QCOMPARE(inUse->value(), 12);
        dialog.findChild<QCheckBox *>(u"changing"_s)->click();
        QVERIFY(inUse->isEnabled());
        QCOMPARE(inUse->singleStep(), 2);
        inUse->setValue(6);
        auto *maximum = dialog.findChild<SizeEdit *>(u"maximum"_s);
        QVERIFY(!maximum->isEnabled());
        dialog.findChild<QCheckBox *>(u"growing"_s)->click();
        QVERIFY(maximum->isEnabled());
        QCOMPARE(maximum->bytes(), 512 * MiB);
        picture(dialog, u"processors"_s);
        const auto *total = dialog.findChild<QLabel *>(u"cpus"_s);
        QVERIFY2(total->text().startsWith(u"12"_s), qPrintable(total->text()));
        // More than are possible in total is refused, not changed behind the back of the user.
        dialog.findChild<QSpinBox *>(u"cores"_s)->setValue(200);
        QVERIFY2(total->text().contains(u"255"_s), qPrintable(total->text()));
        dialog.accept();
        const auto *message = dialog.findChild<KMessageWidget *>(u"message"_s);
        QTRY_VERIFY(!message->isHidden());
        dialog.findChild<QSpinBox *>(u"cores"_s)->setValue(3);
        dialog.accept();
        QTRY_COMPARE(saved.size(), 1);
        const CpuConfig cpu = VmStore::load(*folder)->cpu;
        QVERIFY(cpu.sockets == 2 && cpu.cores == 3 && cpu.threads == 2 && cpu.numa);
        QCOMPARE(cpu.inUse, 6);
        QCOMPARE(VmStore::load(*folder)->memory.maximumMiB, 512);
    }

    // SNAP-12: take, look, change, restore and delete, for a VM that is off.
    void snapshots()
    {
        const Result<QString> folder = makeVm(u"history"_s);
        QVERIFY(folder.has_value());
        VmMonitor monitor;
        MainWindow window(&monitor);
        window.selectVm(*folder);
        window.show();
        monitor.start();
        auto *tab = window.findChild<SnapshotsTab *>();
        auto *tabs = window.findChild<QTabWidget *>();
        QTRY_VERIFY(tabs->isTabVisible(tabs->indexOf(tab)));
        tabs->setCurrentWidget(tab);
        const auto button = [tab](const QString &name) {
            return tab->findChild<QPushButton *>(name);
        };
        auto *tree = tab->findChild<QTreeWidget *>(u"snapshots"_s);
        QTRY_VERIFY(button(u"take"_s)->isEnabled());
        QVERIFY(!button(u"restore"_s)->isEnabled() && !button(u"edit"_s)->isEnabled() && !button(u"delete"_s)->isEnabled());
        picture(window, u"snapshots-none"_s);

        const auto take = [&](const QString &name) {
            QTRY_VERIFY(button(u"take"_s)->isEnabled());
            button(u"take"_s)->click();
            auto *dialog = waitForDialog<SnapshotDialog>();
            QVERIFY(dialog != nullptr);
            auto *edit = dialog->findChild<QLineEdit *>(u"name"_s);
            QVERIFY(!edit->text().isEmpty());
            const auto *ok = dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
            edit->clear();
            QVERIFY(!ok->isEnabled());
            edit->setText(name);
            QVERIFY(ok->isEnabled());
            dialog->findChild<QPlainTextEdit *>(u"description"_s)->setPlainText(u"About <b>%1</b>"_s.arg(name));
            const auto *note = dialog->findChild<QLabel *>(u"statenote"_s);
            QTRY_VERIFY(note->text().contains(u"is off"_s));
            QVERIFY(!dialog->findChild<QCheckBox *>(u"state"_s)->isEnabled());
            picture(*dialog, u"snapshot-take"_s);
            dialog->accept();
        };
        take(u"First"_s);
        QTRY_COMPARE(tree->topLevelItemCount(), 1);
        VmConfig changed = VmStore::load(*folder).value();
        changed.memory.sizeMiB = 512;
        QVERIFY(VmStore::save(*folder, changed).has_value());
        take(u"Second"_s);
        QTRY_COMPARE(tree->findItems(u"Second"_s, Qt::MatchExactly | Qt::MatchRecursive).size(), 1);
        QTreeWidgetItem *first = tree->topLevelItem(0);
        QCOMPARE(first->text(0), u"First"_s);
        QCOMPARE(first->child(0)->text(0), u"Second"_s);
        // The present state comes from the second one.
        QCOMPARE(first->child(0)->childCount(), 1);
        tree->setCurrentItem(first);
        QVERIFY(tab->findChild<QLabel *>(u"details"_s)->text().contains(u"About <b>First</b>"_s));
        picture(window, u"snapshots"_s);

        QTRY_VERIFY(button(u"edit"_s)->isEnabled());
        button(u"edit"_s)->click();
        auto *edit = waitForDialog<SnapshotDialog>();
        QVERIFY(edit != nullptr);
        QCOMPARE(edit->findChild<QLineEdit *>(u"name"_s)->text(), u"First"_s);
        edit->findChild<QLineEdit *>(u"name"_s)->setText(u"second"_s);
        QVERIFY(!edit->findChild<KMessageWidget *>(u"message"_s)->isHidden());
        edit->findChild<QLineEdit *>(u"name"_s)->setText(u"Start"_s);
        edit->accept();
        QTRY_COMPARE(tree->topLevelItem(0)->text(0), u"Start"_s);
        QCOMPARE(tree->currentItem(), tree->topLevelItem(0));

        QTRY_VERIFY(button(u"restore"_s)->isEnabled());
        button(u"restore"_s)->click();
        auto *question = waitForDialog<KMessageDialog>();
        QVERIFY(question != nullptr);
        picture(*question, u"snapshot-restore"_s);
        buttonWithText(question, u"Restore"_s)->click();
        QTRY_COMPARE(VmStore::load(*folder)->memory.sizeMiB, 256);
        QTRY_COMPARE(tree->topLevelItem(0)->childCount(), 2);

        QTRY_VERIFY(button(u"delete"_s)->isEnabled());
        button(u"delete"_s)->click();
        question = waitForDialog<KMessageDialog>();
        QVERIFY(question != nullptr);
        buttonWithText(question, u"Delete"_s)->click();
        QTRY_COMPARE(tree->topLevelItem(0)->text(0), u"Second"_s);
        QTRY_COMPARE(Snapshots::list(*folder)->snapshots.size(), 1);

        // An index that is damaged is said, and nothing is offered.
        QVERIFY(writeFileAtomic(*folder + u"/snapshots/index.json"_s, "{}").has_value());
        tab->reload();
        QTRY_VERIFY(!tab->findChild<KMessageWidget *>(u"snapshotmessage"_s)->isHidden());
        QVERIFY(!button(u"take"_s)->isEnabled());
        window.close();
    }

    void settingsRemoveUnusedImages()
    {
        const Result<QString> folder = makeVm(u"disks"_s);
        QVERIFY(folder.has_value());
        const auto images = [&folder] {
            return QDir(*folder + u"/disks"_s).entryList(QDir::Files);
        };
        const VmManager::DiskSource disk = newDisk(8);
        const auto load = [&folder] {
            return known(*folder);
        };
        QCOMPARE(images().size(), 1);
        {
            SettingsDialog dialog(load(), false, {});
            dialog.show();
            visitPages(dialog);
            dialog.addDisk(disk);
            QTRY_COMPARE(dialog.findChild<QTreeWidget *>(u"drives"_s)->topLevelItemCount(), 2);
            QCOMPARE(images().size(), 2);
            dialog.reject();
        }
        QCOMPARE(images().size(), 1);
        {
            SettingsDialog dialog(load(), false, {});
            QSignalSpy saved(&dialog, &SettingsDialog::saved);
            dialog.show();
            visitPages(dialog);
            auto *drives = dialog.findChild<QTreeWidget *>(u"drives"_s);
            dialog.addDisk(disk);
            QTRY_COMPARE(drives->topLevelItemCount(), 2);
            dialog.addDisk(disk);
            QTRY_COMPARE(drives->topLevelItemCount(), 3);
            drives->setCurrentItem(drives->topLevelItem(1));
            dialog.findChild<QPushButton *>(u"removedrive"_s)->click();
            // The dialog may even go away while it saves.
            dialog.accept();
        }
        QTRY_COMPARE(load().config->disks.size(), 2);
        QTRY_COMPARE(images().size(), 2);
        for (const DiskConfig &used : std::as_const(load().config->disks)) {
            QVERIFY(QFile::exists(VmStore::resolvePath(*folder, used.file)));
        }
    }

    // SER-10
    void serialWithoutKonsole()
    {
        SerialTab tab;
        tab.setComponent(u"kf6/parts/no-such-part"_s);
        tab.show();
        const VmEntry running = invented(u"one"_s, VmState::Running);
        auto *text = tab.findChild<QLabel *>(u"placeholder"_s);
        QVERIFY(text->text().contains(u"not running"_s));
        tab.setVm(&running);
        QVERIFY(text->text().contains(u"Konsole"_s));
        tab.setVm(nullptr);
        QVERIFY(text->text().contains(u"not running"_s));
    }

    // SCR-4: with the focus on the screen, the application's shortcuts belong to the guest.
    void screenTakesShortcuts()
    {
        QWidget window;
        auto *screen = new ScreenWidget(&window);
        QShortcut shortcut(QKeySequence(Qt::CTRL | Qt::Key_N), &window);
        QSignalSpy activated(&shortcut, &QShortcut::activated);
        QSignalSpy leave(screen, &ScreenWidget::leaveRequested);
        window.show();
        window.activateWindow();
        screen->setFocus();
        QTRY_VERIFY(screen->hasFocus());
        QTest::keyClick(screen, Qt::Key_N, Qt::ControlModifier);
        QCOMPARE(activated.size(), 0);
        QTest::keyClick(screen, Qt::Key_G, Qt::ControlModifier | Qt::AltModifier);
        QCOMPARE(leave.size(), 1);
        QCOMPARE(screen->toGuest(QPointF(3, 3)), QPoint(-1, -1));
    }

    // SCR-15, SCR-17.
    void scaling_data()
    {
        QTest::addColumn<Scaling>("scaling");
        QTest::addColumn<QSizeF>("area");
        QTest::addColumn<double>("ratio");
        QTest::addColumn<QRectF>("expected");
        QTest::newRow("shrink, room enough") << Scaling::ShrinkToFit << QSizeF(1000, 800) << 1.0 << QRectF(180, 160, 640, 480);
        QTest::newRow("shrink, too small") << Scaling::ShrinkToFit << QSizeF(320, 300) << 1.0 << QRectF(0, 30, 320, 240);
        QTest::newRow("shrink, desktop at 200 %") << Scaling::ShrinkToFit << QSizeF(1000, 800) << 2.0 << QRectF(180, 160, 640, 480);
        QTest::newRow("fit") << Scaling::Fit << QSizeF(1000, 800) << 1.0 << QRectF(0, 25, 1000, 750);
        QTest::newRow("fit, too small") << Scaling::Fit << QSizeF(320, 300) << 1.0 << QRectF(0, 30, 320, 240);
        QTest::newRow("steps, once") << Scaling::WholeSteps << QSizeF(1000, 800) << 1.0 << QRectF(180, 160, 640, 480);
        QTest::newRow("steps, twice") << Scaling::WholeSteps << QSizeF(1920, 1080) << 1.0 << QRectF(320, 60, 1280, 960);
        QTest::newRow("steps, desktop at 150 %") << Scaling::WholeSteps << QSizeF(1280, 720) << 1.5 << QRectF(640.0 / 3, 40, 2560.0 / 3, 640);
        QTest::newRow("steps, too small") << Scaling::WholeSteps << QSizeF(320, 300) << 1.0 << QRectF(0, 30, 320, 240);
        QTest::newRow("real") << Scaling::RealSize << QSizeF(1000, 800) << 1.0 << QRectF(180, 160, 640, 480);
        QTest::newRow("real, desktop at 200 %") << Scaling::RealSize << QSizeF(1000, 800) << 2.0 << QRectF(340, 280, 320, 240);
    }
    void scaling()
    {
        QFETCH(Scaling, scaling);
        QFETCH(QSizeF, area);
        QFETCH(double, ratio);
        QFETCH(QRectF, expected);
        const QRectF rect = ScreenWidget::place(scaling, {640, 480}, area, ratio);
        const std::unique_ptr<char[]> text(QTest::toString(rect));
        QVERIFY2(std::abs(rect.x() - expected.x()) < 0.01 && std::abs(rect.y() - expected.y()) < 0.01 && std::abs(rect.width() - expected.width()) < 0.01
                     && std::abs(rect.height() - expected.height()) < 0.01,
                 text.get());
        QVERIFY(ScreenWidget::place(scaling, {}, area, ratio).isEmpty());
    }

    // SCR-16, SCR-22.
    void screenPreferences()
    {
        const QUuid vm = QUuid::createUuid();
        QCOMPARE(ScreenPreferences::load(vm), ScreenPreferences());
        const ScreenPreferences wanted{Scaling::WholeSteps, true, false, false, QByteArray("\x01\x00\xff geometry", 12)};
        wanted.save(vm);
        QCOMPARE(ScreenPreferences::load(vm), wanted);
        QCOMPARE(ScreenPreferences::load(QUuid::createUuid()), ScreenPreferences());
        // Another screen of the VM has its own, and both go with the VM.
        QCOMPARE(ScreenPreferences::load(vm, 1), ScreenPreferences());
        wanted.save(vm, 1);
        QCOMPARE(ScreenPreferences::load(vm, 1), wanted);
        ScreenPreferences::forget(vm);
        QCOMPARE(ScreenPreferences::load(vm, 1), ScreenPreferences());
        QCOMPARE(ScreenPreferences::load(vm), ScreenPreferences());
    }

    // SCR-11 to SCR-14, SCR-20, without a guest.
    void screenWindow()
    {
        VmEntry entry = invented(u"one"_s, VmState::Running);
        entry.vm.config = VmConfig();
        entry.vm.config->uuid = QUuid::createUuid();
        entry.vm.config->name = u"one"_s;
        QPointer<ScreenWindow> window = new ScreenWindow(entry.vm.config->uuid);
        QSignalSpy closing(window.data(), &ScreenWindow::closing);
        window->setVm(&entry, nullptr);
        window->open();
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QCOMPARE(window->windowTitle(), u"one"_s);
        auto *bar = window->findChild<ScreenBar *>();
        auto *screen = window->tab()->screenWidget();
        const auto button = [bar](const QString &name) {
            return bar->findChild<QAction *>(name);
        };
        QVERIFY(bar->isVisible() && window->tab()->geometry().top() >= bar->height());
        QSignalSpy shutDown(window.data(), &ScreenWindow::shutDownRequested);
        button(u"shutdown"_s)->trigger();
        QCOMPARE(shutDown.size(), 1);

        // In full screen the bar lies on the picture, and goes away by itself.
        QCursor::setPos(5, 700);
        button(u"fullscreen"_s)->trigger();
        QTRY_VERIFY(window->isFullScreen());
        QCOMPARE(window->tab()->geometry(), window->rect());
        auto *hint = window->findChild<QLabel *>(u"fullscreenhint"_s);
        QVERIFY(bar->isVisible() && hint->isVisible());
        picture(*window, u"screen-fullscreen"_s);
        QTRY_VERIFY_WITH_TIMEOUT(!bar->isVisible(), 8000);
        const auto moveTo = [&window, screen](const QPoint &position) {
            QMouseEvent move(QEvent::MouseMove, screen->mapFrom(window, position), window->mapToGlobal(position), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(screen, &move);
        };
        moveTo({5, 0});
        moveTo({window->width() / 2, 40});
        QVERIFY(!bar->isVisible());
        moveTo({window->width() / 2, 0});
        QVERIFY(bar->isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(!bar->isVisible(), 8000);

        // The keys, from the screen as well.
        screen->setFocus();
        QTest::keyClick(screen, Qt::Key_G, Qt::ControlModifier | Qt::AltModifier);
        QVERIFY(bar->isVisible());
        QTest::keyClick(screen, Qt::Key_F, Qt::ControlModifier | Qt::AltModifier);
        QTRY_VERIFY(!window->isFullScreen());
        QTRY_VERIFY(bar->isVisible() && window->tab()->geometry().top() >= bar->height());

        // The hint comes only once.
        button(u"fullscreen"_s)->trigger();
        QTRY_VERIFY(window->isFullScreen());
        QVERIFY(!hint->isVisible());
        // A stopped VM needs no whole monitor.
        entry.status->state = VmState::Stopped;
        window->setVm(&entry, nullptr);
        QTRY_VERIFY(!window->isFullScreen());
        QVERIFY(!button(u"shutdown"_s)->isEnabled());
        QCOMPARE(closing.size(), 0);
        button(u"return"_s)->trigger();
        QCOMPARE(closing.size(), 1);
        QTRY_VERIFY(window.isNull());
        QVERIFY(!ScreenPreferences::load(entry.vm.config->uuid).geometry.isEmpty());

        // A window that was opened for full screen goes when that ends.
        window = new ScreenWindow(entry.vm.config->uuid);
        entry.status->state = VmState::Running;
        window->setVm(&entry, nullptr);
        QWidget origin;
        window->openFullScreen(&origin, true);
        QTRY_VERIFY(window->isFullScreen());
        // Also when it was asked for once more in the meantime.
        window->openFullScreen(window, false);
        QTest::keyClick(window->tab()->screenWidget(), Qt::Key_F, Qt::ControlModifier | Qt::AltModifier);
        QTRY_VERIFY(window.isNull());
    }

    // SCR-10, SCR-1: without a session there is an explanation instead of a picture.
    void screenPlaceholder()
    {
        ScreenTab tab;
        tab.show();
        const VmEntry entry = invented(u"one"_s, VmState::Stopped);
        tab.setVm(&entry, nullptr);
        QVERIFY(tab.findChild<QLabel *>(u"placeholder"_s)->text().contains(u"not running"_s));
        QVERIFY(tab.picture().isNull());
        QVERIFY(tab.findChild<KMessageWidget *>(u"tablet"_s)->isHidden());
        tab.sendCombination({1});
    }

    // CLP-1, CLP-8: the choice is one for all screens, and anything strange in the file is off.
    void clipboardChoice()
    {
        const QUuid vm = QUuid::createUuid();
        QCOMPARE(ScreenPreferences::loadClipboard(vm), ClipboardMode::Off);
        for (const ClipboardMode mode : {ClipboardMode::Both, ClipboardMode::IntoGuest, ClipboardMode::OutOfGuest, ClipboardMode::Off}) {
            ScreenPreferences::saveClipboard(vm, mode);
            QCOMPARE(ScreenPreferences::loadClipboard(vm), mode);
        }
        ScreenPreferences::saveClipboard(vm, ClipboardMode::Both);
        // The other things that are kept for the VM do not touch it.
        ScreenPreferences().save(vm);
        QCOMPARE(ScreenPreferences::loadClipboard(vm), ClipboardMode::Both);
        KSharedConfig::openStateConfig()->group(u"Screen"_s).group(vm.toString(QUuid::WithoutBraces)).writeEntry("Clipboard", "both");
        QCOMPARE(ScreenPreferences::loadClipboard(vm), ClipboardMode::Off);
        ScreenPreferences::saveClipboard(vm, ClipboardMode::Both);
        ScreenPreferences::forget(vm);
        QCOMPARE(ScreenPreferences::loadClipboard(vm), ClipboardMode::Off);
        QCOMPARE(ScreenPreferences::loadClipboard({}), ClipboardMode::Off);
    }

    // CLP-2 to CLP-6, with the clipboard of a program without a display.
    void clipboardIntoTheGuest()
    {
        using namespace FakeAgent;
        Guest guest;
        guest.start(Linux);
        ClipboardBridge bridge(guest.agent);
        QSignalSpy refused(&bridge, &ClipboardBridge::refused);
        const QByteArray grab = QByteArray(4, '\0') + word(1);
        const Message released{9, QByteArray(4, '\0')};
        const QObject screen;
        const QObject other;
        const QObject *first = &screen;
        const QObject *second = &other;
        QGuiApplication::clipboard()->setText(u"one"_s);
        bridge.setFocused(first, true);
        QVERIFY(guest.isSilent());
        bridge.setMode(ClipboardMode::OutOfGuest);
        QVERIFY(guest.isSilent());
        bridge.setMode(ClipboardMode::IntoGuest);
        QCOMPARE(*guest.receive(), (Message{7, grab}));
        QCOMPARE(guest.paste(), "one");
        QGuiApplication::clipboard()->setText(u"two"_s);
        QCOMPARE(*guest.receive(), (Message{7, grab}));
        QCOMPARE(guest.paste(), "two");

        // Elsewhere on the desktop: the guest has nothing any more, and hears nothing.
        bridge.setFocused(second, false);
        QVERIFY(guest.isSilent());
        bridge.setFocused(first, false);
        QCOMPARE(*guest.receive(), released);
        QGuiApplication::clipboard()->setText(u"private"_s);
        QVERIFY(guest.isSilent());
        QCOMPARE(guest.paste(), "");

        // The keyboard goes from one screen of the VM to the other one, in either order.
        QGuiApplication::clipboard()->setText(u"three"_s);
        bridge.setFocused(first, true);
        QCOMPARE(*guest.receive(), (Message{7, grab}));
        bridge.setFocused(second, true);
        bridge.setFocused(first, false);
        QCOMPARE(*guest.receive(), (Message{7, grab}));
        QCOMPARE(guest.paste(), "three");

        // What a password manager marks.
        auto *secret = new QMimeData;
        secret->setText(u"password"_s);
        secret->setData(u"x-kde-passwordManagerHint"_s, "secret");
        QGuiApplication::clipboard()->setMimeData(secret);
        QCOMPARE(*guest.receive(), released);
        QCOMPARE(guest.paste(), "");
        QCOMPARE(refused.size(), 0);

        // Too large, and no text.
        QGuiApplication::clipboard()->setText(u"four"_s);
        QCOMPARE(*guest.receive(), (Message{7, grab}));
        QGuiApplication::clipboard()->setText(QString(AgentProtocol::MaxText + 1, u'x'));
        QCOMPARE(*guest.receive(), released);
        QCOMPARE(refused.size(), 1);
        auto *unknown = new QMimeData;
        unknown->setData(u"application/x-something"_s, "data");
        QGuiApplication::clipboard()->setMimeData(unknown);
        QVERIFY(guest.isSilent());
        QCOMPARE(guest.paste(), "");
        QCOMPARE(refused.size(), 1);

        // Off works at once.
        QGuiApplication::clipboard()->setText(u"five"_s);
        QCOMPARE(*guest.receive(), (Message{7, grab}));
        bridge.setMode(ClipboardMode::Off);
        QCOMPARE(*guest.receive(), released);
        QCOMPARE(guest.paste(), "");
    }

    void clipboardOutOfTheGuest()
    {
        using namespace FakeAgent;
        Guest guest;
        guest.start(Linux);
        ClipboardBridge bridge(guest.agent);
        QSignalSpy refused(&bridge, &ClipboardBridge::refused);
        const Message request{8, QByteArray(4, '\0') + word(1)};
        const QObject screen;
        const QObject *first = &screen;
        QGuiApplication::clipboard()->setText(u"host"_s);
        // Without the keyboard, or in the other direction only, nobody asks.
        bridge.setMode(ClipboardMode::OutOfGuest);
        guest.send(AgentProtocol::grab(true, {AgentProtocol::Utf8Text}));
        QVERIFY(guest.isSilent());
        bridge.setFocused(first, true);
        guest.send(AgentProtocol::grab(true, {AgentProtocol::Utf8Text}));
        QCOMPARE(*guest.receive(), request);
        guest.send(AgentProtocol::clipboardData(true, AgentProtocol::Utf8Text, "guest"));
        QTRY_COMPARE(QGuiApplication::clipboard()->text(), u"guest"_s);

        // CLP-4: the user went elsewhere before the answer came.
        guest.send(AgentProtocol::grab(true, {AgentProtocol::Utf8Text}));
        QCOMPARE(*guest.receive(), request);
        bridge.setFocused(first, false);
        guest.send(AgentProtocol::clipboardData(true, AgentProtocol::Utf8Text, "late"));
        QVERIFY(guest.isSilent());
        QCOMPARE(QGuiApplication::clipboard()->text(), u"guest"_s);

        // It is not offered back to where it came from.
        bridge.setMode(ClipboardMode::Both);
        bridge.setFocused(first, true);
        guest.send(AgentProtocol::grab(true, {AgentProtocol::Utf8Text}));
        QCOMPARE(*guest.receive(), request);
        guest.send(AgentProtocol::clipboardData(true, AgentProtocol::Utf8Text, "again"));
        QTRY_COMPARE(QGuiApplication::clipboard()->text(), u"again"_s);
        QVERIFY(guest.isSilent());
        bridge.setFocused(first, false);
        bridge.setFocused(first, true);
        QVERIFY(guest.isSilent());

        // Only into the guest: what is copied there stays there, also after a look elsewhere.
        bridge.setMode(ClipboardMode::IntoGuest);
        guest.send(AgentProtocol::grab(true, {AgentProtocol::Utf8Text}));
        QVERIFY(guest.isSilent());
        bridge.setFocused(first, false);
        bridge.setFocused(first, true);
        QVERIFY(guest.isSilent());
        QCOMPARE(QGuiApplication::clipboard()->text(), u"again"_s);
        QGuiApplication::clipboard()->setText(u"newer"_s);
        QCOMPARE(guest.receive()->type, 7U);

        bridge.setMode(ClipboardMode::Both);
        guest.send(AgentProtocol::grab(true, {AgentProtocol::Utf8Text}));
        while (guest.receive()->type != 8) { }
        guest.send(AgentProtocol::clipboardData(true, AgentProtocol::Utf8Text, std::nullopt));
        QTRY_COMPARE(refused.size(), 1);
        QCOMPARE(QGuiApplication::clipboard()->text(), u"newer"_s);
    }

    // BRW-24: which disk, and as it was when.
    void browseDialog()
    {
        VmConfig config = TestSupport::sampleConfig();
        config.name = u"example"_s;
        DiskConfig disk = config.disks.first();
        disk.id = u"disk7"_s;
        config.disks.append(disk);
        disk.id = u"whole"_s;
        disk.physical = PhysicalDiskIdentity{};
        config.disks.append(disk);
        SnapshotIndex snapshots;
        for (const QString &name : {u"Clean install"_s, u"Before the update"_s}) {
            Snapshot snapshot;
            snapshot.id = QString::number(snapshots.snapshots.size() + 1).repeated(8);
            snapshot.name = name;
            snapshot.created = QDateTime(QDate(2026, 12, 20), QTime(9, 30), QTimeZone::UTC);
            snapshots.snapshots.append(snapshot);
        }
        BrowseDialog dialog(config, snapshots);
        auto *disks = dialog.findChild<QComboBox *>(u"disk"_s);
        auto *moments = dialog.findChild<QComboBox *>(u"moment"_s);
        // A disk of this computer is not in it.
        QCOMPARE(disks->findText(u"whole"_s), -1);
        QCOMPARE(disks->count(), BrowseDialog::disksOf(config).size());
        QVERIFY(dialog.snapshot().isEmpty());
        disks->setCurrentIndex(disks->findText(u"disk7"_s));
        moments->setCurrentIndex(1);
        QCOMPARE(dialog.disk(), u"disk7"_s);
        // The newest is the first after the present.
        QCOMPARE(dialog.snapshot(), u"22222222"_s);
        picture(dialog, u"BrowseDialog"_s);
        BrowseDialog plain(config, {});
        QVERIFY(!plain.findChild<QComboBox *>(u"moment"_s)->isEnabled());
    }

    // USE-6.
    /// KEY-1 to KEY-6.
    void typesText()
    {
        QMutex mutex;
        QList<KeyPress> typed;
        std::atomic_bool wait = false;
        TypeTextDialog dialog(u"example"_s, u"us"_s, [&](const QList<KeyPress> &presses, const TaskControl &control) -> Status {
            while (wait) {
                if (control.isCancelled()) {
                    return fail(ErrorCode::Cancelled, u"stopped"_s);
                }
                QThread::msleep(5);
            }
            const QMutexLocker locker(&mutex);
            typed = presses;
            return {};
        });
        QSignalSpy used(&dialog, &TypeTextDialog::layoutUsed);
        dialog.show();
        auto *text = dialog.findChild<QPlainTextEdit *>(u"text"_s);
        auto *hidden = dialog.findChild<QLineEdit *>(u"hiddentext"_s);
        auto *message = dialog.findChild<KMessageWidget *>(u"message"_s);
        auto *type = dialog.findChild<QPushButton *>(u"type"_s);
        auto *layout = dialog.findChild<QComboBox *>(u"layout"_s);
        QCOMPARE(layout->currentData().toString(), u"us"_s);
        QVERIFY(!type->isEnabled() && !dialog.findChild<QCheckBox *>(u"enter"_s)->isChecked());

        // Said before anything is sent.
        text->setPlainText(u"caf<é> €"_s);
        QVERIFY(!type->isEnabled());
        QVERIFY(!message->isHidden() && message->text().contains(u"é €"_s));
        picture(dialog, u"TypeTextMissing"_s);
        if (const int german = layout->findData(u"de"_s); german >= 0) {
            layout->setCurrentIndex(german);
            QVERIFY(type->isEnabled() && message->isHidden());
            layout->setCurrentIndex(layout->findData(u"us"_s));
        }

        // A hidden text is not shown in the message either.
        text->setPlainText(u"Ab"_s);
        dialog.findChild<QCheckBox *>(u"hide"_s)->click();
        QVERIFY(text->isHidden() && text->toPlainText().isEmpty() && !hidden->isHidden());
        QCOMPARE(hidden->text(), u"Ab"_s);
        QCOMPARE(hidden->echoMode(), QLineEdit::Password);
        hidden->setText(u"Abé"_s);
        QVERIFY(!type->isEnabled() && !message->text().contains(u'é'));
        hidden->setText(u"Ab"_s);
        dialog.findChild<QCheckBox *>(u"enter"_s)->click();
        picture(dialog, u"TypeText"_s);

        // Closing stops the typing first and leaves the text.
        wait = true;
        type->click();
        QVERIFY(!type->isEnabled() && !hidden->isEnabled());
        dialog.reject();
        QTRY_VERIFY(type->isEnabled());
        QVERIFY(dialog.isVisible());
        QCOMPARE(hidden->text(), u"Ab"_s);
        wait = false;
        type->click();
        QTRY_VERIFY(!dialog.isVisible());
        QCOMPARE(typed, (QList<KeyPress>{{.key = KEY_A, .shift = true}, {.key = KEY_B}, {.key = KEY_ENTER}}));
        QCOMPARE(used.last().first().toString(), u"us"_s);

        // More than one line asks first.
        typed.clear();
        dialog.findChild<QCheckBox *>(u"hide"_s)->click();
        text->setPlainText(u"a\nb"_s);
        dialog.show();
        type->click();
        QTest::qWait(50);
        QVERIFY(dialog.isVisible() && type->isEnabled());
        const QMutexLocker locker(&mutex);
        QVERIFY(typed.isEmpty());
    }

    void picturesOnTheClipboard()
    {
        using namespace FakeAgent;
        Guest guest;
        guest.start(Linux);
        ClipboardBridge bridge(guest.agent);
        QSignalSpy refused(&bridge, &ClipboardBridge::refused);
        const QObject screen;
        QClipboard &clipboard = *QGuiApplication::clipboard();
        const QByteArray selection(4, '\0');
        const auto paste = [&guest] {
            guest.send(AgentProtocol::request(true, AgentProtocol::PngPicture));
            const std::optional<Message> answer = guest.receive();
            return answer && answer->type == 4 ? answer->data.sliced(4) : QByteArray("no answer");
        };
        QImage image(40, 30, QImage::Format_RGB32);
        image.fill(Qt::blue);
        bridge.setMode(ClipboardMode::Both);
        bridge.setFocused(&screen, true);
        (void)guest.receive();

        // As a picture of a program, and as a file of a program.
        clipboard.setImage(image);
        QCOMPARE(*guest.receive(), (Message{7, selection + word(2)}));
        const QByteArray got = paste();
        QVERIFY(got.startsWith(word(2)));
        QCOMPARE(QImage::fromData(got.sliced(4), "PNG").convertToFormat(QImage::Format_RGB32), image);
        auto *both = new QMimeData;
        both->setText(u"cells"_s);
        both->setData(u"image/png"_s, "a png");
        clipboard.setMimeData(both);
        QCOMPARE(*guest.receive(), (Message{7, selection + word(1) + word(2)}));
        QCOMPARE(paste(), word(2) + "a png");
        QCOMPARE(guest.paste(), "cells");

        // Too large is found out when a program wants it.
        auto *large = new QMimeData;
        large->setData(u"image/png"_s, QByteArray(AgentProtocol::MaxPicture + 1, 'x'));
        clipboard.setMimeData(large);
        QCOMPARE(*guest.receive(), (Message{7, selection + word(2)}));
        QCOMPARE(paste(), word(0));
        QCOMPARE(refused.size(), 1);
        auto *secret = new QMimeData;
        secret->setData(u"image/png"_s, "a png");
        secret->setData(u"x-kde-passwordManagerHint"_s, "secret");
        clipboard.setMimeData(secret);
        QCOMPARE(*guest.receive(), (Message{9, selection}));
        QCOMPARE(paste(), word(0));

        // Out of the guest, and not back to it.
        const QByteArray png = got.sliced(4);
        guest.send(AgentProtocol::grab(true, {AgentProtocol::PngPicture, 3}));
        QCOMPARE(*guest.receive(), (Message{8, selection + word(2)}));
        guest.send(AgentProtocol::clipboardData(true, AgentProtocol::PngPicture, png));
        QTRY_COMPARE(clipboard.mimeData()->data(u"image/png"_s), png);
        bridge.setFocused(&screen, false);
        bridge.setFocused(&screen, true);
        QVERIFY(guest.isSilent());
        // Text comes first when the guest has both.
        guest.send(AgentProtocol::grab(true, {AgentProtocol::PngPicture, AgentProtocol::Utf8Text}));
        QCOMPARE(*guest.receive(), (Message{8, selection + word(1)}));
        guest.send(AgentProtocol::clipboardData(true, AgentProtocol::Utf8Text, "text"));
        QTRY_COMPARE(clipboard.text(), u"text"_s);
        // The user went elsewhere, or allows only the other direction.
        guest.send(AgentProtocol::grab(true, {AgentProtocol::PngPicture}));
        QCOMPARE(*guest.receive(), (Message{8, selection + word(2)}));
        bridge.setFocused(&screen, false);
        guest.send(AgentProtocol::clipboardData(true, AgentProtocol::PngPicture, png));
        QVERIFY(guest.isSilent());
        QCOMPARE(clipboard.text(), u"text"_s);
        bridge.setMode(ClipboardMode::IntoGuest);
        bridge.setFocused(&screen, true);
        guest.send(AgentProtocol::grab(true, {AgentProtocol::PngPicture}));
        QVERIFY(guest.isSilent());
    }

    // USE-7: from the drop to the last file.
    void droppedFiles()
    {
        using namespace FakeAgent;
        // The path of a socket can only be short.
        const QTemporaryDir runtime(u"/tmp/pvm-XXXXXX"_s);
        const QByteArray before = qgetenv("XDG_RUNTIME_DIR");
        qputenv("XDG_RUNTIME_DIR", QFile::encodeName(runtime.path()));
        const auto restore = qScopeGuard([&before] {
            before.isEmpty() ? qunsetenv("XDG_RUNTIME_DIR") : qputenv("XDG_RUNTIME_DIR", before);
        });
        VmEntry entry = invented(u"one"_s, VmState::Running);
        const QString socketPath = CommandLine::spiceAgentSocket(*Paths::runtimeDir(entry.vm.config->uuid));
        QVERIFY(QDir().mkpath(QFileInfo(socketPath).path()));
        QLocalServer server;
        QVERIFY2(server.listen(socketPath), qPrintable(server.errorString()));
        QStringList paths;
        QMimeData mime;
        QList<QUrl> urls;
        for (const QString &name : {u"one.txt"_s, u"two.txt"_s}) {
            paths.append(runtime.filePath(name));
            QFile file(paths.constLast());
            QVERIFY(file.open(QIODevice::WriteOnly) && file.write("content") == 7);
            urls.append(QUrl::fromLocalFile(paths.constLast()));
        }
        mime.setUrls(urls);

        ScreenTab tab;
        tab.resize(700, 500);
        tab.show();
        QmpSession session(u"/nonexistent/qmp"_s);
        const auto *notice = tab.findChild<QLabel *>(u"notice"_s);
        const auto drop = [&tab](const QMimeData &data, Qt::DropActions actions = Qt::CopyAction | Qt::MoveAction) {
            QDragEnterEvent enter(DragPosition(5, 5), actions, &data, Qt::LeftButton, Qt::NoModifier);
            enter.setAccepted(false);
            QCoreApplication::sendEvent(tab.screenWidget(), &enter);
            QDropEvent event(QPointF(5, 5), actions, &data, Qt::LeftButton, Qt::NoModifier);
            event.setAccepted(false);
            if (enter.isAccepted()) {
                QCoreApplication::sendEvent(tab.screenWidget(), &event);
                // The file manager would remove them after a move.
                if (event.dropAction() != Qt::CopyAction) {
                    return false;
                }
            }
            QCoreApplication::processEvents();
            return enter.isAccepted() && event.isAccepted();
        };
        const auto question = [&tab] {
            KMessageDialog *open = nullptr;
            const QList<KMessageDialog *> dialogs = tab.findChildren<KMessageDialog *>();
            for (KMessageDialog *dialog : dialogs) {
                open = dialog->isVisible() ? dialog : open;
            }
            return open;
        };
        // Nothing runs, so there is nobody to give them to.
        QVERIFY(!drop(mime));
        tab.setVm(&entry, &session);
        QTRY_VERIFY(server.hasPendingConnections());
        QLocalSocket *socket = server.nextPendingConnection();
        QVERIFY(drop(mime));
        QVERIFY(notice->isVisible() && question() == nullptr);

        Reader reader;
        const auto receive = [&reader, socket] {
            std::optional<Message> found;
            (void)QTest::qWaitFor(
                [&] {
                    reader.feed(socket->readAll());
                    found = reader.next();
                    return found.has_value();
                },
                2000);
            return found.value_or(Message{});
        };
        const auto send = [socket](const QByteArray &data) {
            socket->write(data);
            socket->flush();
        };
        QCOMPARE(receive().type, 6U);
        send(announcement(Linux, false));
        QTRY_VERIFY(tab.agentState() == AgentState::Answers);
        QCOMPARE(receive().type, 14U);

        // Only files of this computer, and only when they may be copied.
        QMimeData web;
        web.setUrls({urls.at(0), QUrl(u"https://example.org/file"_s)});
        QMimeData text;
        text.setText(u"text"_s);
        QVERIFY(!drop(web) && !drop(text) && !drop(mime, Qt::MoveAction));
        QMimeData folder;
        folder.setUrls({QUrl::fromLocalFile(runtime.path())});
        QVERIFY(drop(folder));
        QVERIFY(question() == nullptr && notice->text().contains(u"folder"_s));

        // The user says no, and then yes.
        QVERIFY(drop(mime));
        QVERIFY(question() != nullptr);
        question()->done(KMessageDialog::SecondaryAction);
        QTest::qWait(50);
        reader.feed(socket->readAll());
        QVERIFY(!reader.next());
        QVERIFY(drop(mime));
        QVERIFY(question() != nullptr);
        picture(*question(), u"send-files"_s);
        question()->done(KMessageDialog::PrimaryAction);
        const Message first = receive();
        QVERIFY(first.type == 10 && first.data.contains("name=one.txt\nsize=7\n"));
        // One drop at a time.
        QVERIFY(drop(mime));
        QVERIFY(question() == nullptr && notice->text().contains(u"Wait"_s));
        const auto status = [&send](const Message &file, AgentProtocol::FileResult result) {
            send(message(Type::FileStatus, file.data.first(4) + word(static_cast<quint32>(result))));
        };
        status(first, AgentProtocol::FileResult::CanSendData);
        QVERIFY(receive().data.endsWith("content"));
        status(first, AgentProtocol::FileResult::Success);
        const Message second = receive();
        QVERIFY(second.data.contains("name=two.txt\n"));
        status(second, AgentProtocol::FileResult::CanSendData);
        QCOMPARE(receive().type, 12U);
        status(second, AgentProtocol::FileResult::Success);
        QTRY_VERIFY(notice->text().contains(u"2 files"_s));

        // Stopped with the button.
        tab.offerFiles({paths.at(0)});
        question()->done(KMessageDialog::PrimaryAction);
        QCOMPARE(receive().type, 10U);
        QTRY_VERIFY(tab.findChild<QProgressDialog *>(u"files"_s) != nullptr);
        Q_EMIT tab.findChild<QProgressDialog *>(u"files"_s)->canceled();
        QCOMPARE(receive().type, 11U);
        QVERIFY(question() == nullptr);
        // The guest says no.
        tab.offerFiles({paths.at(0)});
        question()->done(KMessageDialog::PrimaryAction);
        status(receive(), AgentProtocol::FileResult::NotEnoughSpace);
        QTRY_VERIFY(question() != nullptr);
        question()->done(0);
        tab.setVm(nullptr, nullptr);
    }

    // SCR-28.
    void followedSize()
    {
        QCOMPARE(ScreenFollower::wanted({1001, 701}), QSize(1000, 700));
        QCOMPARE(ScreenFollower::wanted({200, 900}), QSize(640, 900));
        QCOMPARE(ScreenFollower::wanted({3840, 100}), QSize(3840, 480));
    }

    // SND-5, SND-6, without a sound server.
    void soundWithoutServer()
    {
        const QUuid vm = QUuid::createUuid();
        QCOMPARE(GuestSound::vmOf(u"plasma-vm."_s + vm.toString(QUuid::WithoutBraces)), vm);
        QVERIFY(GuestSound::vmOf(u"plasma-vm."_s).isNull() && GuestSound::vmOf(u"firefox"_s).isNull() && GuestSound::vmOf({}).isNull());
        GuestSound sound;
        sound.setMuted(vm, true);
        sound.start();
        sound.start();
        sound.setMuted(vm, true);
        QTest::qWait(50);
        QVERIFY(!sound.isAvailable(vm) && !sound.isMuted(vm));
    }

    // AGT-3, CLP-1, SCR-27, SND-6, SND-8: the menus and the overview of the main window.
    void workingTogether()
    {
        VmSnapshot snapshot;
        snapshot.entries = {invented(u"alpha"_s, VmState::Stopped), invented(u"beta"_s, VmState::Stopped)};
        snapshot.entries[1].vm.config->sound = {SoundModel::Hda, SoundOutput::PipeWire, true, std::nullopt};
        VmMonitor monitor([&snapshot] {
            return snapshot;
        });
        MainWindow window(&monitor);
        window.show();
        monitor.start();
        QTRY_VERIFY(monitor.isLoaded());
        const QUuid vm = snapshot.entries.at(0).vm.config->uuid;
        const auto action = [&window](const QString &name) {
            return window.actionCollection()->action(name);
        };
        const auto direction = [&](ClipboardMode mode) {
            const QList<QAction *> all = action(u"screen_clipboard"_s)->menu()->actions();
            return *std::ranges::find_if(all, [mode](const QAction *one) {
                return one->data().toInt() == static_cast<int>(mode);
            });
        };
        QVERIFY(direction(ClipboardMode::Off)->isChecked());
        direction(ClipboardMode::IntoGuest)->trigger();
        QCOMPARE(ScreenPreferences::loadClipboard(vm), ClipboardMode::IntoGuest);
        QVERIFY(action(u"screen_follow"_s)->isChecked());
        action(u"screen_follow"_s)->trigger();
        QVERIFY(!ScreenPreferences::load(vm).followWindow);
        QVERIFY(!action(u"screen_mute"_s)->isEnabled());

        auto *list = window.findChild<QTreeView *>(u"vmlist"_s);
        QVERIFY(!list->model()->index(0, 0).data(Qt::ToolTipRole).toString().contains(u"microphone"_s));
        QVERIFY(list->model()->index(1, 0).data(Qt::ToolTipRole).toString().contains(u"microphone"_s));
        list->setCurrentIndex(list->model()->index(1, 0));
        QVERIFY(direction(ClipboardMode::Off)->isChecked() && action(u"screen_follow"_s)->isChecked());
        list->setCurrentIndex(list->model()->index(0, 0));
        QVERIFY(direction(ClipboardMode::IntoGuest)->isChecked() && !action(u"screen_follow"_s)->isChecked());
        // From the bar of a window of its own.
        action(u"screen_window"_s)->trigger();
        const QPointer<ScreenWindow> own = waitForDialog<ScreenWindow>();
        QVERIFY(own);
        const auto *barMode = own->findChild<ScreenBar *>()->findChildren<QActionGroup *>().constLast()->checkedAction();
        QCOMPARE(barMode->data().toInt(), static_cast<int>(ClipboardMode::IntoGuest));
        QVERIFY(!own->findChild<QAction *>(u"followwindow"_s)->isChecked());
        own->findChild<ScreenBar *>()->findChildren<QActionGroup *>().constLast()->actions().at(0)->trigger();
        QCOMPARE(ScreenPreferences::loadClipboard(vm), ClipboardMode::Off);
        picture(*own, u"screen-window"_s);
        own->close();
        QTRY_VERIFY(own.isNull());

        OverviewPage page;
        GuestInfo info{AgentState::Silent, {u"guest-name"_s, u"Debian"_s, {u"192.0.2.1"_s}}};
        page.showEntry(snapshot.entries.at(0), {}, info);
        const auto shows = [&page](const QString &text) {
            const QList<QLabel *> labels = page.findChildren<QLabel *>();
            return std::ranges::any_of(labels, [&text](const QLabel *label) {
                return label->text().contains(text);
            });
        };
        QVERIFY(shows(u"guest-name"_s) && shows(u"192.0.2.1"_s) && shows(u"spice-vdagent"_s));
        info.agent = AgentState::Answers;
        page.showEntry(snapshot.entries.at(0), {}, info);
        QVERIFY(shows(u"Answers"_s));
    }

    // AGT-2, SND-7.
    void settingsWorkTogether()
    {
        const Result<QString> folder = makeVm(u"together"_s);
        QVERIFY(folder.has_value());
        {
            SettingsDialog dialog(known(*folder), false, {});
            dialog.show();
            visitPages(dialog);
            auto *spice = dialog.findChild<QCheckBox *>(u"spiceagent"_s);
            auto *microphone = dialog.findChild<QCheckBox *>(u"microphone"_s);
            auto *output = dialog.findChild<QCheckBox *>(u"soundoutput"_s);
            QVERIFY(!spice->isChecked() && !microphone->isEnabled());
            spice->setChecked(true);
            dialog.findChild<QCheckBox *>(u"qemuagent"_s)->setChecked(true);
            auto *card = dialog.findChild<QComboBox *>(u"sound"_s);
            card->setCurrentIndex(card->findData(static_cast<int>(SoundModel::Hda)));
            output->setChecked(true);
            microphone->setChecked(true);
            const auto warns = [&dialog] {
                const QList<QLabel *> labels = dialog.findChildren<QLabel *>();
                return std::ranges::any_of(labels, [](const QLabel *label) {
                    return label->text().contains(u"listen"_s) && !label->isHidden();
                });
            };
            QVERIFY(warns());
            // Without its sound here there is no microphone either.
            output->setChecked(false);
            QVERIFY(!microphone->isChecked() && !microphone->isEnabled() && !warns());
            output->setChecked(true);
            microphone->setChecked(true);
            dialog.button(QDialogButtonBox::Ok)->click();
            QTRY_VERIFY(!dialog.isVisible());
        }
        const VmConfig saved = VmStore::load(*folder).value();
        QVERIFY(saved.agents.spice && saved.agents.qemu && saved.agents.pci && saved.sound.microphone);
        {
            SettingsDialog dialog(known(*folder), false, {});
            dialog.show();
            visitPages(dialog);
            QVERIFY(dialog.findChild<QCheckBox *>(u"microphone"_s)->isChecked());
            dialog.findChild<QCheckBox *>(u"spiceagent"_s)->setChecked(false);
            dialog.findChild<QCheckBox *>(u"qemuagent"_s)->setChecked(false);
            dialog.button(QDialogButtonBox::Ok)->click();
            QTRY_VERIFY(!dialog.isVisible());
        }
        QVERIFY(!VmStore::load(*folder)->agents.pci);
    }

    // HW-14: a VM without a display adapter says so, and the setting counts from the next start.
    void screenWithoutAdapter()
    {
        ScreenTab tab;
        tab.show();
        const auto *text = tab.findChild<QLabel *>(u"placeholder"_s);
        QmpSession first(u"/nonexistent/qmp"_s);
        VmEntry entry = invented(u"one"_s, VmState::Running);
        entry.vm.config->video = {VideoModel::None, 1};
        tab.setVm(&entry, &first);
        QVERIFY(text->text().contains(u"no display adapter"_s));
        entry.vm.config->video = {VideoModel::Vga, 1};
        tab.setVm(&entry, &first);
        QVERIFY(text->text().contains(u"no display adapter"_s));
        tab.setVm(&entry, nullptr);
        QVERIFY(text->text().contains(u"not running"_s));
        tab.setVm(nullptr, nullptr);
    }

private:
    static bool waitForDialogGone()
    {
        const QList<QWidget *> widgets = QApplication::topLevelWidgets();
        return std::ranges::none_of(widgets, [](const QWidget *widget) {
            return qobject_cast<const KMessageDialog *>(widget) != nullptr && widget->isVisible();
        });
    }
    static bool waitForInputGone()
    {
        const QList<QWidget *> widgets = QApplication::topLevelWidgets();
        return std::ranges::none_of(widgets, [](const QWidget *widget) {
            return qobject_cast<const QInputDialog *>(widget) != nullptr && widget->isVisible();
        });
    }
};

int main(int argc, char **argv)
{
    // No USB device or disk of this computer (TST-31).
    const QTemporaryDir host;
    qputenv("PLASMA_VM_HOST_ROOT", host.path().toUtf8());
    // Message boxes play a sound; nobody wants to hear the tests.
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
    qputenv("PLASMA_VM_UNIT_PREFIX", QByteArray("plasma-vm-windowtest" + QByteArray::number(::getpid()) + "-"));
    qputenv("PLASMA_VM_LAUNCHER", PVM_LAUNCHER_BINARY);
    qputenv("PLASMA_VM_CLI", PVM_CLI_BINARY);
    // Never the wallet of the desktop (TST-40).
    qputenv("PLASMA_VM_WALLET_BUS", "unix:path=/nonexistent");
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QPA_PLATFORMTHEME", "");
    // The same few systems everywhere, whatever database is installed.
    qputenv("OSINFO_SYSTEM_DIR", PVM_TEST_OSINFO_DIR);
    qputenv("LANGUAGE", "en");
    // Gettext translates nothing in the locale "C". Threads format texts, so it is not changed later.
    qunsetenv("LC_ALL");
    qputenv("LANG", "C.UTF-8");
    const QByteArray before = std::setlocale(LC_MESSAGES, nullptr);
    const bool isThere = std::setlocale(LC_MESSAGES, "en_US.UTF-8") != nullptr;
    std::setlocale(LC_MESSAGES, before.constData());
    qputenv("LC_MESSAGES", isThere ? "en_US.UTF-8" : "");
    QApplication application(argc, argv);
    KLocalizedString::setApplicationDomain("plasma-virtual-machines");
    QApplication::setApplicationName(u"plasma-virtual-machines"_s);
    QIcon::setThemeName(u"breeze"_s);
    WindowTest test;
    return TestSupport::runPart(test, argc, argv);
}

#include "windowtest.moc"
