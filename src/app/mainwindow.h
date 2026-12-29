// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "browse/browsing.h"
#include "host/hostcheck.h"
#include "host/usbdevices.h"
#include "hostcheckdialog.h"
#include "lifecycle/vmmonitor.h"
#include "manualwindow.h"
#include "networkmapwindow.h"
#include "openrequest.h"
#include "qmp/qemuguestagent.h"
#include "screenpreferences.h"
#include "util/taskcontrol.h"

#include <KXmlGuiWindow>

#include <QDeadlineTimer>
#include <QHash>
#include <QQueue>
#include <QString>
#include <QTimer>
#include <QUuid>

#include <functional>
#include <memory>

class KActionMenu;
class QActionGroup;
class KMessageWidget;
class QLabel;
class QTreeView;
class QSplitter;
class QStackedWidget;
class QTabWidget;

namespace PlasmaVm
{

class GuestSound;
class OverviewPage;
class ScreenTab;
class ScreenWindow;
class SerialTab;
class SettingsDialog;
class SnapshotsTab;
class Notifier;
class TrayIcon;
class VmListModel;

/// The main window: the virtual machines on the left, the selected one on the right.
class MainWindow : public KXmlGuiWindow
{
    Q_OBJECT

public:
    /// @p monitor must be started by the caller and outlive the window.
    explicit MainWindow(VmMonitor *monitor, QWidget *parent = nullptr);
    ~MainWindow() override;

    /// Selects the VM in @p folder, now or as soon as it is known.
    void selectVm(const QString &folder);
    [[nodiscard]] QString selectedFolder() const;

    /// Shows what the host lacks (WIN-6).
    void showHostProblems(const QList<CheckResult> &results);
    /// Runs the host checks and shows their outcome.
    void checkHost();
    /// All checks with what to do about them (POL-1).
    void openHostCheck();
    void openManual();
    /// The drawing of the networks (MAP-1).
    void openNetworkMap();

    /// From now on, closing the window leaves the application in the tray (TRAY-2). @p tray outlives the window.
    void setTray(TrayIcon *tray);
    /// What tells the desktop about things while nobody looks here. It has to exist longer than this window.
    void setNotifier(Notifier *notifier);
    /// Shows the window in front of the others.
    void present();
    /// Does what somebody asked from outside, or tells why it cannot (WIN-26). Each waits for the one before it.
    void handle(const Result<OpenRequest> &request);
    /// Ends the application. The virtual machines go on.
    void quit();

protected:
    bool queryClose() override;

private:
    using Operation = std::function<Status()>;

    void setupActions();
    /// The switch for the marks in Dolphin (DOL-18).
    void addMarksAction();
    void addSleepAction();
    QAction *addVmAction(const QString &name, const QString &icon, const QString &text, void (MainWindow::*slot)());

    [[nodiscard]] const VmEntry *selected() const;
    void onSnapshot();
    void updateSelection();
    void updateActions();

    /// Runs @p operation on the VM in @p folder outside this thread. Meanwhile the list
    /// shows @p busyText and the VM's actions are off. @p finished follows, also after an error.
    void run(const QString &folder, const QString &busyText, const Operation &operation, std::function<void()> finished = {});

    /// @p source is an ISO file or a disk image to begin with, or empty.
    void newVmFrom(const QString &source);
    void newVm();
    void start();
    void startFolder(const QString &folder, VmControl::Keep keep = VmControl::Keep::Changes);
    void startThrowaway();
    /// Goes on when the user agreed to what the settings name of this computer.
    void withAgreement(const QString &folder, const QString &busyText, const QString &button, const QString &icon, std::function<void()> next);
    /// Makes something new from the VM in @p folder and shows how far it is. The result is the folder to select.
    using CopyOperation = std::function<Result<QString>(const TaskControl &)>;
    void runCopy(const QString &folder, const QString &text, CopyOperation operation, std::function<void()> finished = {});
    void cloneVm();
    void makeTemplate();
    void undoTemplate();
    void askForTemplate(const KnownVm &vm, const QStringList &advice, bool running, bool isWindows);
    /// Shows the window for typing a text into a VM (KEY-1). @p parent is the window with its screen.
    void typeTextInto(const VmEntry &entry, QWidget *parent);
    /// Tells the desktop how a long task ended, when no window of the application is in front (NOTE-3).
    void tellEnd(const QString &task, const QString &folder, const Status &result);
    void exportVm();
    void openViewer();
    /// Commands in the guest (GCM-1).
    void runInGuest();
    void firstStart();
    void putFirstStart(const KnownVm &vm, const Result<QByteArray> &disc);
    /// The user says that Microsoft Windows is installed (UNA-10).
    void endInstallation();
    /// The name of the selected group, or empty.
    [[nodiscard]] QString selectedGroup() const;
    void fillGroupMenu();
    void setGroup(const QUuid &vm, const QString &group);
    void askNewGroup(const QUuid &vm);
    void renameGroup(const QString &group);
    /// Shows the order in which a group starts (ORD-1).
    void orderGroup(const QString &group);
    /// Writes a group to one file (GRP-1).
    void exportGroup(const QString &group);
    void askGroupFile(const QString &group, const QList<KnownVm> &vms);
    void agreeWithGroup(const QString &group, const QList<KnownVm> &vms, qsizetype next);
    /// Starts or shuts down a group, in its order when it has one (ORD-2).
    struct GroupRun;
    void runGroup(const QString &group, const QList<const VmEntry *> &entries, bool starts);
    void nextOfGroup(const std::shared_ptr<GroupRun> &group);
    void waitInGroup(const std::shared_ptr<GroupRun> &group, const KnownVm &vm);
    void lookInGroup(const std::shared_ptr<GroupRun> &group, const KnownVm &vm, const QDeadlineTimer &deadline);
    void changeGroups(const std::function<Status(Groups &)> &edit);
    /// Opens the groups as the user left them.
    void applyExpansion();
    /// Usable, with a known state, and nothing is being done with it now.
    [[nodiscard]] bool isReady(const VmEntry &entry) const;
    void showDiskImages();
    void openDiskImages(const KnownVm &vm, const QString &result);
    void importVm();
    void importFile(const QString &file);
    /// Takes the next request when nothing is in its way (WIN-30).
    void nextRequest();
    void carryOut(const OpenRequest &request);
    void insertInto(const VmEntry &entry, const QString &file);
    void insertInDrive(const QString &folder, const CdromConfig &drive, const QString &file);
    void attachTo(const VmEntry &entry, const QString &file);
    /// Opens the settings of the selected VM, or returns null when it cannot have any now.
    SettingsDialog *openSettings();
    /// Waits for the agent of the guest, which answers a moment after its screen is shown (DOL-8).
    void sendTo(const QUuid &vm, const QStringList &files, const QDeadlineTimer &patience);
    [[nodiscard]] QStringList takenNames() const;
    /// The start itself, outside the thread of the window.
    /// All known VMs, for operations that must look at the others too. Not for the user
    /// interface thread.
    static QList<KnownVm> allVms();
    static Status startIn(const QString &folder, VmControl::Keep keep = VmControl::Keep::Changes);
    void startAgreed(const QString &folder, VmControl::Keep keep);
    void browseFiles();
    void browseImage(const QString &file);
    void browseChosen(std::function<Result<Browsing::Choice>()> choose);
    void openChosen(const Browsing::Choice &choice);
    /// Shows the USB devices of this computer, and which of them the selected VM has (USB-4).
    void fillUsbMenu();
    void fillCaptureMenu();
    void setCapture(const VmEntry &entry, const NicConfig &nic, bool on);
    void startCapture(const VmEntry &entry, const QString &nic);
    /// Offers what makes a capture possible from the next start (NET-30).
    void offerCaptureLater(const VmEntry &entry, const QString &nic);
    void connectUsb(const VmConfig &config, const UsbDevices::Device &device);
    void shutDown();
    void powerOff();
    void pause();
    void resume();
    void reset();
    void editSettings();
    void rename();
    void deleteVm();
    void openFolder();
    void openUrl(const QString &path, const QString &mimeType);
    void saveScreenshot();
    void insertMedium(const QString &driveId);
    void changeMedium(const QString &folder, const QString &driveId, const QString &file, bool force);
    void giveNewIdentity();
    void addTablet();
    static Status addTabletTo(const QString &folder);
    void shutDownVm(const VmEntry &entry);
    void pauseVm(const VmEntry &entry);
    void resumeVm(const VmEntry &entry);
    /// Closing hides the window only while the tray has a way back to it.
    void followTray();

    [[nodiscard]] const VmEntry *findByUuid(const QUuid &vm) const;
    /// The window of a screen of the selected VM, or null.
    [[nodiscard]] ScreenWindow *selectedWindow(int console = 0) const;
    /// Gives the screen of the selected VM a window of its own (SCR-13).
    ScreenWindow *makeScreenWindow(int console = 0);
    void toggleScreenWindow();
    void toggleOtherScreen(int console);
    void toggleFullScreen();
    void updateScreenWindows();
    void setClipboard(ClipboardMode mode);
    /// Shows whether each VM is muted (SND-6).
    void updateSound();
    /// Asks the selected guest for its name and addresses, now and then while they are shown (AGT-7).
    void refreshFacts();
    void removeLocation(const QString &location);

    VmMonitor *m_monitor;
    TrayIcon *m_tray = nullptr;
    Notifier *m_notifier = nullptr;
    bool m_quitting = false;
    VmListModel *m_model;
    QTreeView *m_list;
    QSplitter *m_splitter;
    QStackedWidget *m_pages;
    QTabWidget *m_tabs;
    OverviewPage *m_overview;
    ScreenTab *m_screen;
    SerialTab *m_serial;
    SnapshotsTab *m_snapshots;
    KMessageWidget *m_hostMessage;
    QPointer<HostCheckDialog> m_hostCheck;
    QPointer<ManualWindow> m_manual;
    QPointer<NetworkMapWindow> m_networkMap;
    KMessageWidget *m_registryMessage;
    KActionMenu *m_keysMenu = nullptr;
    KActionMenu *m_usbMenu = nullptr;
    KActionMenu *m_captureMenu = nullptr;
    KActionMenu *m_groupMenu = nullptr;
    QStringList m_collapsed;
    KActionMenu *m_scalingMenu = nullptr;
    QActionGroup *m_scaling = nullptr;
    /// The screens that are not shown in this window.
    QHash<std::pair<QUuid, int>, ScreenWindow *> m_screens;
    KActionMenu *m_otherScreens = nullptr;
    KActionMenu *m_clipboardMenu = nullptr;
    QActionGroup *m_clipboard = nullptr;
    GuestSound *m_sound;
    QTimer m_factsTimer;
    /// The VM that m_facts is about.
    QUuid m_factsVm;
    GuestFacts m_facts;
    bool m_askingFacts = false;
    QHash<QString, QString> m_busy;
    /// The row the window shows; kept while the list is rebuilt.
    QString m_current;
    /// To select once it appears in the list.
    QString m_wanted;
    bool m_updating = false;
    /// What others asked and has to wait.
    QQueue<OpenRequest> m_requests;
    QTimer m_requestTimer;
    /// A request is being looked at, and has no window yet.
    bool m_isOpening = false;
};

} // namespace PlasmaVm
