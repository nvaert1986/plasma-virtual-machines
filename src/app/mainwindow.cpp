// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "mainwindow.h"

#include "browse/browsing.h"
#include "browsedialog.h"
#include "capturedialog.h"
#include "clonedialog.h"
#include "config/vmstore.h"
#include "diskfilesdialog.h"
#include "firststartedit.h"
#include "fortigatestartdialog.h"
#include "guestcommanddialog.h"
#include "guestsound.h"
#include "hints.h"
#include "hostcheckdialog.h"
#include "importdialog.h"
#include "inputcapture.h"
#include "lifecycle/guestcontrol.h"
#include "lifecycle/otherviewer.h"
#include "lifecycle/runningconfig.h"
#include "lifecycle/sleepguard.h"
#include "lifecycle/throwaway.h"
#include "lifecycle/usbcontrol.h"
#include "manage/imageuse.h"
#include "manage/templates.h"
#include "manage/vmexport.h"
#include "manage/vmimport.h"
#include "manage/vmmanager.h"
#include "manualwindow.h"
#include "messages.h"
#include "networklinkedit.h"
#include "newvmwizard.h"
#include "notifier.h"
#include "osinfo/oslist.h"
#include "overviewpage.h"
#include "profile/appliances.h"
#include "registry/localaccess.h"
#include "screenbar.h"
#include "screenpreferences.h"
#include "screentab.h"
#include "screenwindow.h"
#include "serialtab.h"
#include "settingsdialog.h"
#include "snapshotstab.h"
#include "storage/wallet.h"
#include "taskhandle.h"
#include "trayicon.h"
#include "typetextdialog.h"
#include "unattended/firststart.h"
#include "unattended/unattendedinstall.h"
#include "usageview.h"
#include "util/background.h"
#include "util/paths.h"
#include "vmlistmodel.h"

#include <KActionCollection>
#include <KActionMenu>
#include <KConfigGroup>
#include <KFormat>
#include <KIO/JobUiDelegateFactory>
#include <KIO/OpenUrlJob>
#include <KLocalizedString>
#include <KMessageDialog>
#include <KMessageWidget>
#include <KPluginMetaData>
#include <KSharedConfig>
#include <KStandardAction>
#include <KStandardGuiItem>
#include <KWindowSystem>

#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QProgressDialog>
#include <QPushButton>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

bool isFloppy(const VmConfig &config, const QString &driveId)
{
    return std::ranges::contains(config.floppies, driveId, &FloppyConfig::id);
}

/// How often a guest is asked for its addresses while they are shown.
constexpr int FactsMs = 15000;

KConfigGroup windowConfig()
{
    return KSharedConfig::openConfig()->group(u"MainWindow"_s);
}

} // namespace

MainWindow::MainWindow(VmMonitor *monitor, QWidget *parent)
    : KXmlGuiWindow(parent)
    , m_monitor(monitor)
    , m_model(new VmListModel(this))
    , m_sound(new GuestSound(this))
{
    auto *central = new QWidget(this);
    auto *layout = new QVBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    m_hostMessage = new KMessageWidget(central);
    m_hostMessage->setObjectName("host"_L1);
    m_hostMessage->setWordWrap(true);
    auto *showChecks = new QAction(i18nc("@action:button", "Show All Checks…"), m_hostMessage);
    connect(showChecks, &QAction::triggered, this, &MainWindow::openHostCheck);
    m_hostMessage->addAction(showChecks);
    m_hostMessage->hide();
    m_registryMessage = new KMessageWidget(central);
    m_registryMessage->setObjectName("registry"_L1);
    m_registryMessage->setMessageType(KMessageWidget::Error);
    m_registryMessage->setCloseButtonVisible(false);
    m_registryMessage->setWordWrap(true);
    m_registryMessage->hide();
    layout->addWidget(m_hostMessage);
    layout->addWidget(m_registryMessage);

    m_splitter = new QSplitter(central);
    layout->addWidget(m_splitter, 1);
    m_list = new QTreeView(m_splitter);
    m_list->setObjectName("vmlist"_L1);
    m_list->setAccessibleName(i18nc("@title", "Virtual machines"));
    m_list->setModel(m_model);
    m_list->setIconSize(QSize(32, 32));
    m_list->setHeaderHidden(true);
    m_list->setRootIsDecorated(false);
    m_list->setIndentation(20);
    m_list->setContextMenuPolicy(Qt::ActionsContextMenu);

    m_pages = new QStackedWidget(m_splitter);
    auto *welcome = new QWidget(m_pages);
    auto *welcomeLayout = new QVBoxLayout(welcome);
    auto *welcomeText = new QLabel(i18n("There are no virtual machines yet."), welcome);
    welcomeText->setObjectName("welcome"_L1);
    welcomeText->setAlignment(Qt::AlignCenter);
    auto *welcomeButton = new QPushButton(QIcon::fromTheme(u"list-add"_s), i18nc("@action:button", "New Virtual Machine…"), welcome);
    connect(welcomeButton, &QPushButton::clicked, this, &MainWindow::newVm);
    welcomeLayout->addStretch();
    welcomeLayout->addWidget(welcomeText);
    welcomeLayout->addWidget(welcomeButton, 0, Qt::AlignHCenter);
    welcomeLayout->addStretch();
    m_pages->addWidget(welcome);

    m_tabs = new QTabWidget(m_pages);
    m_tabs->setDocumentMode(true);
    m_overview = new OverviewPage(m_tabs);
    m_screen = new ScreenTab(m_tabs);
    m_serial = new SerialTab(m_tabs);
    m_snapshots = new SnapshotsTab(m_tabs);
    m_tabs->addTab(m_overview, QIcon::fromTheme(u"documentinfo"_s), i18nc("@title:tab", "Overview"));
    m_tabs->addTab(m_screen, QIcon::fromTheme(u"video-display"_s), i18nc("@title:tab", "Screen"));
    m_tabs->addTab(m_serial, QIcon::fromTheme(u"utilities-terminal"_s), i18nc("@title:tab", "Serial Console"));
    m_tabs->addTab(m_snapshots, QIcon::fromTheme(u"view-history"_s), i18nc("@title:tab", "Snapshots"));
    m_pages->addWidget(m_tabs);
    m_splitter->addWidget(m_list);
    m_splitter->addWidget(m_pages);
    m_splitter->setStretchFactor(0, 0);
    m_splitter->setStretchFactor(1, 1);
    m_splitter->setChildrenCollapsible(false);
    m_splitter->setSizes({260, 800});
    if (const QByteArray state = windowConfig().readEntry("Splitter", QByteArray()); !state.isEmpty()) {
        m_splitter->restoreState(state);
    }
    m_wanted = windowConfig().readEntry("Selected", QString());
    setCentralWidget(central);

    setupActions();
    setupGUI(QSize(1100, 760), KXmlGuiWindow::ToolBar | KXmlGuiWindow::Keys | KXmlGuiWindow::Save | KXmlGuiWindow::Create);
    if (QAction *manual = actionCollection()->action(u"help_contents"_s)) {
        // The usual one looks for a manual in the Help Center.
        manual->disconnect(SIGNAL(triggered(bool)));
        connect(manual, &QAction::triggered, this, &MainWindow::openManual);
    }

    connect(m_list->selectionModel(), &QItemSelectionModel::currentChanged, this, [this](const QModelIndex &current) {
        if (!m_updating) {
            m_current = current.data(VmListModel::PathRole).toString();
            m_wanted.clear();
            updateSelection();
        }
    });
    m_collapsed = windowConfig().readEntry("CollapsedGroups", QStringList());
    const auto remember = [this](const QModelIndex &index, bool collapsed) {
        const VmListModel::Group *group = m_model->groupAt(index);
        if (m_updating || group == nullptr) {
            return;
        }
        m_collapsed.removeAll(group->name);
        if (collapsed) {
            m_collapsed.append(group->name);
        }
        KConfigGroup config = windowConfig();
        config.writeEntry("CollapsedGroups", m_collapsed);
    };
    connect(m_list, &QTreeView::collapsed, this, [remember](const QModelIndex &index) {
        remember(index, true);
    });
    connect(m_list, &QTreeView::expanded, this, [remember](const QModelIndex &index) {
        remember(index, false);
    });
    connect(m_monitor, &VmMonitor::changed, this, &MainWindow::onSnapshot);
    connect(m_monitor, &VmMonitor::sessionClosing, this, [this](const QUuid &uuid) {
        const VmEntry *entry = selected();
        if (entry != nullptr && entry->vm.config && entry->vm.config->uuid == uuid) {
            m_screen->release();
        }
        for (ScreenWindow *window : std::as_const(m_screens)) {
            if (window->vm() == uuid) {
                window->release();
            }
        }
    });
    connect(m_screen, &ScreenTab::leaveRequested, this, [this] {
        m_list->setFocus(Qt::ShortcutFocusReason);
    });
    connect(m_screen, &ScreenTab::tabletRequested, this, &MainWindow::addTablet);
    connect(m_screen, &ScreenTab::pictureChanged, this, &MainWindow::updateActions);
    connect(m_screen, &ScreenTab::agentChanged, this, &MainWindow::updateSelection, Qt::QueuedConnection);
    connect(m_sound, &GuestSound::changed, this, &MainWindow::updateSound);
    connect(m_tabs, &QTabWidget::currentChanged, this, &MainWindow::refreshFacts);
    connect(m_snapshots, &SnapshotsTab::requested, this, [this](const QString &folder, const QString &busyText, const SnapshotsTab::Work &work) {
        auto notes = std::make_shared<QStringList>();
        run(
            folder,
            busyText,
            [work, notes]() -> Status {
                const Result<QStringList> done = work();
                if (!done) {
                    return fail(done.error());
                }
                *notes = *done;
                return {};
            },
            [this, folder, notes] {
                if (folder == m_current) {
                    m_snapshots->showNotes(*notes);
                    m_snapshots->reload();
                }
            });
    });
    connect(&m_factsTimer, &QTimer::timeout, this, &MainWindow::refreshFacts);
    m_factsTimer.start(FactsMs);
    connect(m_screen, &ScreenTab::fullScreenRequested, this, &MainWindow::toggleFullScreen);
    connect(m_screen, &ScreenTab::returnRequested, this, &MainWindow::toggleScreenWindow);
    connect(m_screen, &ScreenTab::capturedChanged, this, [this](bool captured) {
        // SCR-20.
        const VmEntry *entry = selected();
        const QString name = entry != nullptr ? displayName(*entry) : QString();
        setCaption(captured ? i18nc("@title:window %1 is a virtual machine", "%1 (Ctrl+Alt+G gives the mouse back)", name) : name);
    });
    connect(m_overview, &OverviewPage::insertRequested, this, &MainWindow::insertMedium);
    connect(m_overview, &OverviewPage::ejectRequested, this, [this](const QString &driveId) {
        changeMedium(m_current, driveId, {}, false);
    });
    connect(m_overview, &OverviewPage::newIdentityRequested, this, &MainWindow::giveNewIdentity);
    connect(m_overview, &OverviewPage::renameRequested, this, &MainWindow::rename);
    connect(m_overview, &OverviewPage::openFolderRequested, this, &MainWindow::openFolder);
    connect(m_overview, &OverviewPage::openCaptureRequested, this, [this](const QString &file) {
        openUrl(file, u"application/vnd.tcpdump.pcap"_s);
    });
    connect(m_overview, &OverviewPage::removeLocationRequested, this, &MainWindow::removeLocation);

    // Loading the database takes a moment; until then the list shows identifiers.
    runInBackground(this, &OsList::all, [this](const QList<OsEntry> &entries) {
        QHash<QString, QString> names;
        for (const OsEntry &entry : entries) {
            names.insert(entry.id, entry.name);
        }
        m_model->setSystemNames(names);
        updateSelection();
    });
    m_requestTimer.setSingleShot(true);
    connect(&m_requestTimer, &QTimer::timeout, this, &MainWindow::nextRequest);
    if (m_monitor->isLoaded()) {
        onSnapshot();
    } else {
        updateSelection();
    }
}

MainWindow::~MainWindow()
{
    KConfigGroup config = windowConfig();
    config.writeEntry("Splitter", m_splitter->saveState());
    config.writeEntry("Selected", m_current);
    // The screen uses connections that belong to the monitor.
    m_monitor->disconnect(this);
    m_screen->disconnect(this);
    m_screen->release();
    delete m_manual;
    delete m_networkMap;
    const QHash<std::pair<QUuid, int>, ScreenWindow *> screens = std::exchange(m_screens, {});
    for (ScreenWindow *window : screens) {
        window->disconnect(this);
        window->close();
        delete window;
    }
}

QAction *MainWindow::addVmAction(const QString &name, const QString &icon, const QString &text, void (MainWindow::*slot)())
{
    auto *action = new QAction(QIcon::fromTheme(icon), text, this);
    actionCollection()->addAction(name, action);
    connect(action, &QAction::triggered, this, slot);
    return action;
}

void MainWindow::addSleepAction()
{
    auto *action = new QAction(i18nc("@action", "Pause Virtual Machines While This Computer Sleeps"), this);
    action->setCheckable(true);
    action->setChecked(SleepGuard::isOn());
    action->setToolTip(i18nc("@info:tooltip", "Each virtual machine has a setting of its own as well"));
    actionCollection()->addAction(u"sleep_pause"_s, action);
    connect(action, &QAction::toggled, this, [this](bool on) {
        if (const Status changed = SleepGuard::setOn(on); !changed) {
            Messages::showError(this, changed.error());
        }
    });
}

void MainWindow::addMarksAction()
{
    // Only with the package that puts them there (DOL-26).
    if (!KPluginMetaData(u"kf6/overlayicon/plasmavirtualmachinesoverlay"_s).isValid()) {
        return;
    }
    auto *action = new QAction(i18nc("@action", "Mark Images of Virtual Machines in Dolphin"), this);
    action->setCheckable(true);
    action->setChecked(ImageUse::marksAreShown());
    actionCollection()->addAction(u"file_marks"_s, action);
    connect(action, &QAction::toggled, this, [this](bool shown) {
        if (const Status changed = ImageUse::showMarks(shown); !changed) {
            Messages::showError(this, changed.error());
        }
    });
}

void MainWindow::setupActions()
{
    KActionCollection *actions = actionCollection();
    addMarksAction();
    addSleepAction();
    actions->setDefaultShortcut(addVmAction(u"vm_new"_s, u"list-add"_s, i18nc("@action", "New…"), &MainWindow::newVm), QKeySequence::New);
    QAction *start = addVmAction(u"vm_start"_s, u"media-playback-start"_s, i18nc("@action", "Start"), &MainWindow::start);
    actions->setDefaultShortcut(start, Qt::CTRL | Qt::Key_Return);
    QAction *throwaway =
        addVmAction(u"vm_start_throwaway"_s, u"edit-clear-history"_s, i18nc("@action", "Start Without Keeping Changes"), &MainWindow::startThrowaway);
    throwaway->setToolTip(i18nc("@info:tooltip", "When it is off again, everything on its disks is as before"));
    QAction *shutDown = addVmAction(u"vm_shutdown"_s, u"system-shutdown"_s, i18nc("@action", "Shut Down"), &MainWindow::shutDown);
    shutDown->setToolTip(i18nc("@info:tooltip", "Ask the guest to shut down"));
    QAction *powerOff = addVmAction(u"vm_poweroff"_s, u"process-stop"_s, i18nc("@action", "Power Off…"), &MainWindow::powerOff);
    powerOff->setToolTip(i18nc("@info:tooltip", "End the virtual machine at once, like pulling the plug"));
    addVmAction(u"vm_pause"_s, u"media-playback-pause"_s, i18nc("@action", "Pause"), &MainWindow::pause);
    addVmAction(u"vm_resume"_s, u"media-playback-start"_s, i18nc("@action", "Resume"), &MainWindow::resume);
    addVmAction(u"vm_reset"_s, u"system-reboot"_s, i18nc("@action", "Reset…"), &MainWindow::reset);
    addVmAction(u"vm_run"_s, u"system-run"_s, i18nc("@action", "Run a Command in the Guest…"), &MainWindow::runInGuest);
    addVmAction(u"vm_settings"_s, u"configure"_s, i18nc("@action", "Settings…"), &MainWindow::editSettings);
    addVmAction(u"vm_first_start"_s, u"user-identity"_s, i18nc("@action", "First Start…"), &MainWindow::firstStart)
        ->setToolTip(i18nc("@info:tooltip", "Give a guest with cloud-init its name, account and address"));
    actions->setDefaultShortcut(addVmAction(u"vm_rename"_s, u"edit-rename"_s, i18nc("@action", "Rename…"), &MainWindow::rename), Qt::Key_F2);
    addVmAction(u"vm_disks"_s, u"drive-harddisk"_s, i18nc("@action", "Disk Images…"), &MainWindow::showDiskImages);
    addVmAction(u"vm_clone"_s, u"edit-copy"_s, i18nc("@action", "Clone…"), &MainWindow::cloneVm);
    addVmAction(u"vm_from_template"_s, u"list-add"_s, i18nc("@action", "New From Template…"), &MainWindow::cloneVm);
    addVmAction(u"vm_make_template"_s, u"document-duplicate"_s, i18nc("@action", "Make a Template…"), &MainWindow::makeTemplate);
    addVmAction(u"vm_undo_template"_s, u"edit-undo"_s, i18nc("@action", "Turn Into a Virtual Machine"), &MainWindow::undoTemplate);
    addVmAction(u"vm_import"_s, u"document-import"_s, i18nc("@action", "Import…"), &MainWindow::importVm);
    addVmAction(u"vm_installed"_s, u"dialog-ok-apply"_s, i18nc("@action", "Installation Is Ready"), &MainWindow::endInstallation);
    addVmAction(u"vm_export"_s, u"document-export"_s, i18nc("@action", "Export…"), &MainWindow::exportVm);
    addVmAction(u"vm_delete"_s, u"edit-delete"_s, i18nc("@action", "Delete…"), &MainWindow::deleteVm);
    addVmAction(u"vm_open_folder"_s, u"document-open-folder"_s, i18nc("@action", "Open Folder"), &MainWindow::openFolder);
    addVmAction(u"vm_browse"_s, u"folder-remote"_s, i18nc("@action", "Browse Files…"), &MainWindow::browseFiles)
        ->setToolTip(i18nc("@info:tooltip", "Shows the files on the disks in the file manager, while the virtual machine is off"));
    addVmAction(u"screen_viewer"_s, u"krdc"_s, i18nc("@action", "Open in Another Viewer"), &MainWindow::openViewer)
        ->setToolTip(i18nc("@info:tooltip", "Shows the screen in remote-viewer. Switch it on in the settings first, on the page Special Connections"));
    addVmAction(u"screen_save"_s, u"camera-photo"_s, i18nc("@action", "Save Picture of the Screen…"), &MainWindow::saveScreenshot);

    m_usbMenu = new KActionMenu(QIcon::fromTheme(u"drive-removable-media-usb"_s), i18nc("@action", "USB Devices"), this);
    m_usbMenu->setToolTip(i18nc("@info:tooltip", "Gives a USB device of this computer to the virtual machine, for now"));
    m_usbMenu->setPopupMode(QToolButton::InstantPopup);
    m_usbMenu->menu()->setToolTipsVisible(true);
    actions->addAction(u"vm_usb"_s, m_usbMenu);
    connect(m_usbMenu->menu(), &QMenu::aboutToShow, this, &MainWindow::fillUsbMenu);

    m_captureMenu = new KActionMenu(QIcon::fromTheme(u"network-wired"_s), i18nc("@action", "Capture Network Traffic"), this);
    m_captureMenu->setToolTip(i18nc("@info:tooltip", "Writes the traffic of a network card to a file for Wireshark"));
    m_captureMenu->setPopupMode(QToolButton::InstantPopup);
    m_captureMenu->menu()->setToolTipsVisible(true);
    actions->addAction(u"vm_capture"_s, m_captureMenu);
    connect(m_captureMenu->menu(), &QMenu::aboutToShow, this, &MainWindow::fillCaptureMenu);
    m_groupMenu = new KActionMenu(QIcon::fromTheme(u"folder"_s), i18nc("@action", "Group"), this);
    m_groupMenu->setToolTip(i18nc("@info:tooltip", "Puts virtual machines together in the list"));
    m_groupMenu->setPopupMode(QToolButton::InstantPopup);
    m_groupMenu->menu()->setToolTipsVisible(true);
    actions->addAction(u"vm_group"_s, m_groupMenu);
    connect(m_groupMenu->menu(), &QMenu::aboutToShow, this, &MainWindow::fillGroupMenu);

    m_keysMenu = new KActionMenu(QIcon::fromTheme(u"input-keyboard"_s), i18nc("@action", "Send Keys"), this);
    m_keysMenu->setPopupMode(QToolButton::InstantPopup);
    actions->addAction(u"screen_keys"_s, m_keysMenu);
    const QList<KeyCombination> combinations = keyCombinations();
    for (const KeyCombination &combination : combinations) {
        if (combination.newPart) {
            m_keysMenu->addSeparator();
        }
        auto *action = new QAction(combination.text, this);
        actions->addAction(combination.name, action);
        connect(action, &QAction::triggered, this, [this, codes = combination.codes] {
            m_screen->sendCombination(codes);
        });
        m_keysMenu->addAction(action);
    }
    m_keysMenu->addSeparator();
    auto *typeText = new QAction(QIcon::fromTheme(u"input-keyboard"_s), i18nc("@action", "Type Text…"), this);
    typeText->setToolTip(i18nc("@info:tooltip", "Types a text into a guest that shares no clipboard, such as at a login"));
    actions->addAction(u"screen_type"_s, typeText);
    connect(typeText, &QAction::triggered, this, [this] {
        if (const VmEntry *entry = selected(); entry != nullptr && entry->vm.config) {
            typeTextInto(*entry, this);
        }
    });
    m_keysMenu->addAction(typeText);

    m_scalingMenu = new KActionMenu(QIcon::fromTheme(u"zoom"_s), i18nc("@action", "Scaling"), this);
    m_scalingMenu->setPopupMode(QToolButton::InstantPopup);
    actions->addAction(u"screen_scaling"_s, m_scalingMenu);
    m_scaling = makeScalingActions(this, [this](Scaling scaling) {
        m_screen->setScaling(scaling);
    });
    const QList<QAction *> ways = m_scaling->actions();
    for (QAction *way : ways) {
        m_scalingMenu->addAction(way);
    }
    m_scalingMenu->menu()->setToolTipsVisible(true);
    QAction *follow = makeFollowAction(this);
    actions->addAction(u"screen_follow"_s, follow);
    connect(follow, &QAction::triggered, this, [this](bool on) {
        m_screen->setFollowWindow(on);
    });
    m_clipboardMenu = new KActionMenu(QIcon::fromTheme(u"edit-paste"_s), i18nc("@action", "Clipboard"), this);
    m_clipboardMenu->setPopupMode(QToolButton::InstantPopup);
    m_clipboardMenu->setToolTip(Hints::spiceAgent());
    actions->addAction(u"screen_clipboard"_s, m_clipboardMenu);
    m_clipboard = makeClipboardActions(this, [this](ClipboardMode mode) {
        setClipboard(mode);
    });
    const QList<QAction *> directions = m_clipboard->actions();
    for (QAction *direction : directions) {
        m_clipboardMenu->addAction(direction);
    }
    m_clipboardMenu->menu()->setToolTipsVisible(true);
    QAction *mute = makeMuteAction(this);
    actions->addAction(u"screen_mute"_s, mute);
    connect(mute, &QAction::triggered, this, [this](bool muted) {
        if (const VmEntry *entry = selected(); entry != nullptr && entry->vm.config) {
            m_sound->setMuted(entry->vm.config->uuid, muted);
        }
    });
    auto *shortcuts = new QAction(QIcon::fromTheme(u"preferences-desktop-keyboard"_s), i18nc("@option:check", "System Shortcuts to the Guest"), this);
    shortcuts->setCheckable(true);
    shortcuts->setToolTip(i18nc("@info:tooltip", "Alt+Tab, Meta and the like work in the guest. In full screen they always do."));
    actions->addAction(u"screen_shortcuts"_s, shortcuts);
    connect(shortcuts, &QAction::triggered, this, [this](bool on) {
        m_screen->setShortcutsToGuest(on);
    });
    QAction *ownWindow = addVmAction(u"screen_window"_s, u"window-new"_s, i18nc("@option:check", "In a Window of Its Own"), &MainWindow::toggleScreenWindow);
    ownWindow->setCheckable(true);
    m_otherScreens = new KActionMenu(QIcon::fromTheme(u"video-display-add"_s, QIcon::fromTheme(u"video-display"_s)), i18nc("@action", "Other Screens"), this);
    m_otherScreens->setToolTip(i18nc("@info:tooltip", "Plug in another monitor. How many there can be is in the settings."));
    m_otherScreens->setPopupMode(QToolButton::InstantPopup);
    actions->addAction(u"screen_others"_s, m_otherScreens);
    for (int console = 1; console < Limits::MaxScreens; ++console) {
        auto *other = new QAction(i18nc("@option:check", "Screen %1", console + 1), this);
        other->setCheckable(true);
        actions->addAction(u"screen_%1"_s.arg(console + 1), other);
        connect(other, &QAction::triggered, this, [this, console] {
            toggleOtherScreen(console);
        });
        m_otherScreens->addAction(other);
    }
    QAction *fullScreen = addVmAction(u"screen_fullscreen"_s, u"view-fullscreen"_s, i18nc("@action", "Full Screen"), &MainWindow::toggleFullScreen);
    fullScreen->setAutoRepeat(false);
    fullScreen->setToolTip(i18nc("@info:tooltip", "Show the screen of the virtual machine on the whole monitor"));
    actions->setDefaultShortcut(fullScreen, Qt::CTRL | Qt::ALT | Qt::Key_F);

    addVmAction(u"network_map"_s, u"network-workgroup"_s, i18nc("@action", "Networks…"), &MainWindow::openNetworkMap);
    auto *check = addVmAction(u"check_computer"_s, u"dialog-ok-apply"_s, i18nc("@action", "Check This Computer…"), &MainWindow::openHostCheck);
    check->setToolTip(i18nc("@info:tooltip", "What this computer has and lacks for virtual machines"));
    KStandardAction::quit(this, &MainWindow::quit, actions);

    for (const QString &name : {u"vm_start"_s,
                                u"vm_start_throwaway"_s,
                                u"vm_shutdown"_s,
                                u"vm_poweroff"_s,
                                u"vm_pause"_s,
                                u"vm_resume"_s,
                                u"vm_reset"_s,
                                u"vm_settings"_s,
                                u"vm_rename"_s,
                                u"vm_group"_s,
                                u"vm_browse"_s,
                                u"vm_open_folder"_s,
                                u"vm_delete"_s}) {
        m_list->addAction(actions->action(name));
    }
}

const VmEntry *MainWindow::selected() const
{
    return m_monitor->find(m_current);
}

QString MainWindow::selectedGroup() const
{
    const VmListModel::Group *group = m_model->groupAt(m_model->indexOf(m_current));
    return group == nullptr ? QString() : group->name;
}

void MainWindow::applyExpansion()
{
    // Selecting a VM opens its group, which is not what the user asked for when the list is only new.
    const bool before = std::exchange(m_updating, true);
    const QList<VmListModel::Group> &groups = m_model->groups();
    m_list->setRootIsDecorated(!groups.isEmpty());
    for (int row = 0; row < groups.size(); ++row) {
        m_list->setExpanded(m_model->index(row, 0), !m_collapsed.contains(groups.at(row).name));
    }
    m_updating = before;
}

QString MainWindow::selectedFolder() const
{
    return m_current;
}

void MainWindow::selectVm(const QString &folder)
{
    m_wanted = folder;
    onSnapshot();
}

void MainWindow::onSnapshot()
{
    const VmSnapshot &snapshot = m_monitor->snapshot();
    m_updating = true;
    m_model->setSnapshot(snapshot);
    QModelIndex index = m_model->indexOf(m_wanted);
    if (index.isValid()) {
        m_wanted.clear();
    } else {
        index = m_model->indexOf(m_current);
    }
    if (!index.isValid() && m_model->rowCount() > 0) {
        index = m_model->index(0, 0);
    }
    if (m_list->currentIndex() != index) {
        m_list->setCurrentIndex(index);
    }
    applyExpansion();
    m_current = index.data(VmListModel::PathRole).toString();
    m_updating = false;
    if (snapshot.registryError) {
        m_registryMessage->setText(Messages::asRichText(snapshot.registryError->fullText()));
        m_registryMessage->show();
    } else {
        m_registryMessage->hide();
    }
    if (std::ranges::any_of(snapshot.entries, [](const VmEntry &entry) {
            return entry.state() == VmState::Running && entry.vm.config && entry.vm.config->sound.output == SoundOutput::PipeWire;
        })) {
        m_sound->start();
    }
    updateScreenWindows();
    updateSelection();
    if (m_tray != nullptr) {
        m_tray->setEntries(snapshot.entries);
    }
}

const VmEntry *MainWindow::findByUuid(const QUuid &vm) const
{
    const QList<VmEntry> &entries = m_monitor->snapshot().entries;
    const auto found = std::ranges::find_if(entries, [&vm](const VmEntry &entry) {
        return entry.vm.usable() && entry.vm.validConfig().uuid == vm;
    });
    return found == entries.cend() ? nullptr : &*found;
}

ScreenWindow *MainWindow::selectedWindow(int console) const
{
    const VmEntry *entry = selected();
    return entry != nullptr && entry->vm.config ? m_screens.value({entry->vm.config->uuid, console}) : nullptr;
}

void MainWindow::updateScreenWindows()
{
    // Closing one changes the list.
    const QHash<std::pair<QUuid, int>, ScreenWindow *> screens = m_screens;
    for (ScreenWindow *window : screens) {
        if (const VmEntry *entry = findByUuid(window->vm())) {
            window->setVm(entry, m_monitor->session(window->vm()));
        } else {
            window->close();
        }
    }
}

ScreenWindow *MainWindow::makeScreenWindow(int console)
{
    const VmEntry *entry = selected();
    if (entry == nullptr || !entry->vm.usable()) {
        return nullptr;
    }
    const QUuid vm = entry->vm.validConfig().uuid;
    // A screen is in one place at a time: this one lets go first.
    if (console == 0) {
        m_screen->release();
    }
    auto *window = new ScreenWindow(vm, console);
    m_screens.insert({vm, console}, window);
    connect(window, &ScreenWindow::closing, this, [this, vm, console] {
        m_screens.remove({vm, console});
        updateSelection();
    });
    connect(window, &ScreenWindow::shutDownRequested, this, [this, vm] {
        if (const VmEntry *running = findByUuid(vm)) {
            shutDownVm(*running);
        }
    });
    connect(window, &ScreenWindow::tabletRequested, this, [this, vm] {
        if (const VmEntry *without = findByUuid(vm)) {
            run(without->vm.folder, i18nc("state of a virtual machine", "Changing"), [folder = without->vm.folder] {
                return addTabletTo(folder);
            });
        }
    });
    connect(window, &ScreenWindow::typeTextRequested, this, [this, vm, window] {
        if (const VmEntry *shown = findByUuid(vm); shown != nullptr && shown->vm.config) {
            typeTextInto(*shown, window);
        }
    });
    connect(window, &ScreenWindow::muteRequested, this, [this, vm](bool muted) {
        m_sound->setMuted(vm, muted);
    });
    updateSelection();
    window->setVm(entry, m_monitor->session(vm));
    window->setSound(m_sound->isAvailable(vm), m_sound->isMuted(vm));
    return window;
}

void MainWindow::setClipboard(ClipboardMode mode)
{
    m_screen->setClipboard(mode);
    // The bars of its other windows show it as well.
    updateScreenWindows();
}

void MainWindow::updateSound()
{
    for (ScreenWindow *window : std::as_const(m_screens)) {
        window->setSound(m_sound->isAvailable(window->vm()), m_sound->isMuted(window->vm()));
    }
    updateActions();
}

void MainWindow::refreshFacts()
{
    const VmEntry *entry = selected();
    const bool answers = entry != nullptr && entry->vm.usable() && entry->state() == VmState::Running && entry->vm.validConfig().agents.qemu;
    if (!answers || m_askingFacts || !m_overview->isVisible() || isMinimized()) {
        return;
    }
    m_askingFacts = true;
    // A guest can take its time, so this is not done here.
    runInBackground(
        this,
        [config = entry->vm.validConfig()] {
            return VmControl::guestFacts(config);
        },
        [this, vm = entry->vm.validConfig().uuid](GuestFacts facts) {
            m_askingFacts = false;
            if (vm != m_factsVm) {
                // The user selected another one meanwhile.
                refreshFacts();
                return;
            }
            if (std::exchange(m_facts, std::move(facts)) != m_facts) {
                updateSelection();
            }
        });
}

void MainWindow::toggleScreenWindow()
{
    if (ScreenWindow *window = selectedWindow()) {
        window->close();
    } else if (ScreenWindow *made = makeScreenWindow()) {
        made->open();
    }
}

void MainWindow::toggleOtherScreen(int console)
{
    if (ScreenWindow *window = selectedWindow(console)) {
        window->close();
    } else if (ScreenWindow *made = makeScreenWindow(console)) {
        made->open();
    }
}

void MainWindow::toggleFullScreen()
{
    if (ScreenWindow *window = selectedWindow()) {
        window->openFullScreen(window, false);
    } else if (ScreenWindow *made = makeScreenWindow()) {
        made->openFullScreen(this, true);
    }
}

void MainWindow::updateSelection()
{
    const VmEntry *entry = selected();
    const LocationProblem *location = m_model->locationAt(m_model->indexOf(m_current));
    QmpSession *session = entry != nullptr && entry->vm.usable() ? m_monitor->session(entry->vm.validConfig().uuid) : nullptr;
    const VmListModel::Group *group = m_model->groupAt(m_model->indexOf(m_current));
    m_pages->setCurrentIndex(entry != nullptr || location != nullptr || group != nullptr ? 1 : 0);
    m_tabs->setTabVisible(m_tabs->indexOf(m_screen), entry != nullptr);
    m_tabs->setTabVisible(m_tabs->indexOf(m_serial), entry != nullptr);
    m_tabs->setTabVisible(m_tabs->indexOf(m_snapshots), entry != nullptr && entry->vm.usable());
    m_screen->setElsewhere(selectedWindow() != nullptr);
    m_screen->setVm(entry, session);
    const QUuid running = session != nullptr ? entry->vm.validConfig().uuid : QUuid();
    if (std::exchange(m_factsVm, running) != running) {
        m_facts = {};
        refreshFacts();
    }
    // Processors and memory can be added while the VM runs, and then follow from the settings.
    const VmConfig used = entry != nullptr && session != nullptr ? entry->vm.validConfig() : VmConfig();
    m_overview->usage()->setVm(running, used.cpu.atStart(), static_cast<qint64>(used.memory.sizeMiB) * 1024 * 1024, session);
    if (entry != nullptr) {
        m_overview->showEntry(*entry, entry->vm.config ? m_model->systemName(entry->vm.config->os) : QString(), {m_screen->agentState(), m_facts});
    } else if (location != nullptr) {
        m_overview->showLocation(*location);
    } else if (group != nullptr) {
        m_overview->showGroup(group->name, m_model->membersOf(*group));
    }
    m_serial->setVm(entry);
    setCaption(entry != nullptr ? displayName(*entry) : group != nullptr ? group->name : QString());
    updateActions();
    m_snapshots->reload();
}

void MainWindow::updateActions()
{
    const VmEntry *entry = selected();
    const bool idle = entry != nullptr && !m_busy.contains(entry->vm.folder);
    const bool usable = idle && entry->vm.usable() && entry->status;
    const VmState state = entry != nullptr ? entry->state() : VmState::Stopped;
    const bool stopped = state == VmState::Stopped;
    const bool alive = usable && (state == VmState::Running || state == VmState::Paused);
    const auto enable = [this](const QString &name, bool enabled) {
        if (QAction *action = actionCollection()->action(name)) {
            action->setEnabled(enabled);
        }
    };
    m_snapshots->setVm(entry, usable);
    // For a group, when there is a VM in it that can.
    const VmListModel::Group *group = m_model->groupAt(m_model->indexOf(m_current));
    const QList<const VmEntry *> members = group != nullptr ? m_model->membersOf(*group) : QList<const VmEntry *>();
    const auto any = [this, &members](VmState wanted) {
        return std::ranges::any_of(members, [this, wanted](const VmEntry *member) {
            return isReady(*member) && !isTemplate(*member) && member->state() == wanted;
        });
    };
    const bool fromTemplate = usable && isTemplate(*entry);
    enable(u"vm_start"_s, (usable && stopped && !fromTemplate) || any(VmState::Stopped));
    enable(u"vm_start_throwaway"_s, usable && stopped && !fromTemplate);
    enable(u"vm_shutdown"_s, (usable && state == VmState::Running) || any(VmState::Running));
    m_groupMenu->setEnabled(group != nullptr || (entry != nullptr && entry->vm.config && !entry->vm.duplicateUuid));
    // Also while an orderly stop waits for a guest that does not react.
    enable(u"vm_poweroff"_s, entry != nullptr && entry->vm.usable() && entry->status && !stopped);
    enable(u"vm_pause"_s, usable && state == VmState::Running);
    enable(u"vm_resume"_s, usable && state == VmState::Paused);
    enable(u"vm_reset"_s, alive);
    m_usbMenu->setEnabled(alive);
    m_captureMenu->setEnabled(alive);
    enable(u"vm_settings"_s, usable);
    enable(u"vm_run"_s, usable && entry->state() == VmState::Running && entry->vm.validConfig().agents.qemu);
    enable(u"vm_rename"_s, group != nullptr || (idle && entry->vm.config && !entry->vm.duplicateUuid && stopped));
    enable(u"vm_disks"_s, usable && stopped);
    enable(u"vm_first_start"_s, usable && stopped && !fromTemplate);
    // Only there while it means something.
    const bool installing = usable && entry->status->isInstalling();
    actionCollection()->action(u"vm_installed"_s)->setVisible(installing);
    enable(u"vm_installed"_s, installing);
    const auto show = [this, &enable](const QString &name, bool visible, bool enabled) {
        actionCollection()->action(name)->setVisible(visible);
        enable(name, enabled);
    };
    show(u"vm_clone"_s, !fromTemplate, usable && stopped && !installing);
    // Also for a running one with a guest agent, which can run sysprep (TPL-6).
    const bool prepares = usable && state == VmState::Running && entry->vm.config && entry->vm.config->agents.qemu;
    show(u"vm_make_template"_s, !fromTemplate, ((usable && stopped) || prepares) && !installing);
    show(u"vm_from_template"_s, fromTemplate, fromTemplate);
    show(u"vm_undo_template"_s, fromTemplate, fromTemplate);
    enable(u"vm_export"_s, usable && stopped);
    enable(u"vm_delete"_s, idle && entry->vm.config && !entry->vm.duplicateUuid && stopped);
    enable(u"vm_browse"_s, usable && stopped && entry->vm.config && !BrowseDialog::disksOf(*entry->vm.config).isEmpty());
    enable(u"vm_open_folder"_s, !m_current.isEmpty() && group == nullptr);
    const bool picture = !m_screen->picture().isNull();
    enable(u"screen_save"_s, picture);
    enable(u"screen_keys"_s, picture);
    enable(u"screen_viewer"_s, alive && entry->vm.config && OtherViewer::isPossible(*entry->vm.config));
    // Also before there is a picture, so that the start of the guest is seen there.
    QAction *ownWindow = actionCollection()->action(u"screen_window"_s);
    ownWindow->setEnabled(entry != nullptr && entry->vm.usable());
    ownWindow->setChecked(selectedWindow() != nullptr);
    enable(u"screen_fullscreen"_s, alive);
    const int screens = entry != nullptr && entry->vm.config ? entry->vm.config->video.screens : 1;
    m_otherScreens->setEnabled(alive && screens > 1);
    for (int console = 1; console < Limits::MaxScreens; ++console) {
        QAction *other = actionCollection()->action(u"screen_%1"_s.arg(console + 1));
        other->setVisible(console < screens);
        other->setChecked(selectedWindow(console) != nullptr);
    }
    enable(u"screen_scaling"_s, entry != nullptr);
    showScaling(m_scaling, m_screen->preferences().scaling);
    QAction *shortcuts = actionCollection()->action(u"screen_shortcuts"_s);
    shortcuts->setEnabled(entry != nullptr && InputCapture::canCaptureKeyboard());
    shortcuts->setChecked(m_screen->preferences().shortcutsToGuest);
    QAction *follow = actionCollection()->action(u"screen_follow"_s);
    follow->setEnabled(entry != nullptr);
    follow->setChecked(m_screen->preferences().followWindow);
    enable(u"screen_clipboard"_s, entry != nullptr && entry->vm.usable());
    showClipboard(m_clipboard, m_screen->clipboard());
    const QUuid vm = entry != nullptr && entry->vm.config ? entry->vm.config->uuid : QUuid();
    showMuted(actionCollection()->action(u"screen_mute"_s), m_sound->isAvailable(vm), m_sound->isMuted(vm));
    const QList<QAction *> keys = m_keysMenu->menu()->actions();
    for (QAction *action : keys) {
        action->setEnabled(picture);
    }
}

void MainWindow::run(const QString &folder, const QString &busyText, const Operation &operation, std::function<void()> finished)
{
    m_busy.insert(folder, busyText);
    m_model->setBusy(folder, busyText);
    updateActions();
    // The object that waits for the thread has this window as its parent.
    // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks)
    runInBackground(this, operation, [this, folder, busyText, operation, finished = std::move(finished)](const Status &result) {
        // Power off may have replaced an orderly stop that is still waiting.
        if (m_busy.value(folder) == busyText) {
            m_busy.remove(folder);
            m_model->setBusy(folder, {});
        }
        m_monitor->refresh();
        updateActions();
        if (finished) {
            finished();
        }
        if (!result && result.error().code == ErrorCode::FilesOpen) {
            const VmEntry *entry = m_monitor->find(folder);
            Messages::askDangerous(this,
                                   i18nc("@title:window", "Files Are Open"),
                                   result.error().message + u"\n\n"_s + i18n("Close them and go on? A program that reads one of the files gets an error."),
                                   i18nc("@action:button", "Close Files"),
                                   u"document-close"_s,
                                   [this, folder, busyText, operation, vm = entry == nullptr ? KnownVm{} : entry->vm] {
                                       run(folder, busyText, [vm, operation]() -> Status {
                                           const Status ended = Browsing::endFor(vm);
                                           return ended ? operation() : ended;
                                       });
                                   });
            return;
        }
        if (!result && result.error().code != ErrorCode::Cancelled) {
            Messages::showError(this, result.error());
        }
    });
}

void MainWindow::newVm()
{
    newVmFrom({});
}

void MainWindow::newVmFrom(const QString &source)
{
    auto *wizard = new NewVmWizard(this);
    if (!source.isEmpty()) {
        wizard->setSourceFile(source);
    }
    wizard->setAttribute(Qt::WA_DeleteOnClose);
    connect(wizard, &NewVmWizard::created, this, [this](const QString &folder, bool startIt) {
        m_wanted = folder;
        m_monitor->refresh();
        if (startIt) {
            m_tabs->setCurrentWidget(m_screen);
            startFolder(folder);
        }
    });
    wizard->open();
}

bool MainWindow::isReady(const VmEntry &entry) const
{
    return !m_busy.contains(entry.vm.folder) && entry.vm.usable() && entry.status;
}

void MainWindow::start()
{
    if (const VmListModel::Group *group = m_model->groupAt(m_model->indexOf(m_current))) {
        runGroup(group->name, m_model->membersOf(*group), true);
        return;
    }
    startFolder(m_current);
}

void MainWindow::startThrowaway()
{
    startFolder(m_current, VmControl::Keep::Nothing);
}

void MainWindow::startFolder(const QString &folder, VmControl::Keep keep)
{
    withAgreement(folder,
                  i18nc("state of a virtual machine", "Starting"),
                  i18nc("@action:button", "Agree and Start"),
                  u"media-playback-start"_s,
                  [this, folder, keep] {
                      const VmEntry *entry = keep == VmControl::Keep::Nothing ? m_monitor->find(folder) : nullptr;
                      const bool isKnown = entry != nullptr && entry->vm.config.has_value();
                      const QStringList kept = isKnown ? Throwaway::unprotected(*entry->vm.config) : QStringList();
                      if (!isKnown || kept.isEmpty()) {
                          startAgreed(folder, keep);
                          return;
                      }
                      Messages::askDangerous(this,
                                             i18nc("@title:window", "Start Without Keeping Changes"),
                                             Throwaway::question(entry->vm.config->name, kept),
                                             i18nc("@action:button", "Start"),
                                             u"media-playback-start"_s,
                                             [this, folder, keep] {
                                                 startAgreed(folder, keep);
                                             });
                  });
}

void MainWindow::withAgreement(const QString &folder, const QString &busyText, const QString &button, const QString &icon, std::function<void()> next)
{
    // What a copy from elsewhere names, the user has to agree to first (CFG-36). Looking reads the disk
    // images, which can be on a slow disk.
    struct Look {
        VmConfig config;
        QStringList things;
    };
    const auto look = std::make_shared<Look>();
    run(
        folder,
        busyText,
        [folder, look]() -> Status {
            // Settings that cannot be read are reported by what follows.
            if (const Result<VmConfig> config = VmStore::load(folder)) {
                *look = Look{*config, LocalAccess::open(folder, *config)};
            }
            return {};
        },
        [this, folder, look, button, icon, next = std::move(next)] {
            if (look->things.isEmpty()) {
                next();
                return;
            }
            Messages::askDangerous(this,
                                   i18nc("@title:window", "Things of This Computer"),
                                   LocalAccess::question(look->config.name, look->things),
                                   button,
                                   icon,
                                   [this, folder, look, next] {
                                       if (const Status agreed = LocalAccess::agree(folder, look->config); !agreed) {
                                           Messages::showError(this, agreed.error());
                                           return;
                                       }
                                       next();
                                   });
        });
}

void MainWindow::runCopy(const QString &folder, const QString &text, CopyOperation operation, std::function<void()> finished)
{
    auto *task = new TaskHandle(this);
    auto *progress = new QProgressDialog(this);
    progress->setWindowTitle(i18nc("@title:window", "Plasma Virtual Machines"));
    progress->setLabelText(text);
    progress->setMinimumDuration(400);
    progress->setAutoReset(false);
    progress->setAutoClose(false);
    progress->setRange(0, 100);
    progress->setValue(0);
    connect(task, &TaskHandle::progressed, progress, &QProgressDialog::setValue);
    connect(progress, &QProgressDialog::canceled, task, &TaskHandle::cancel);
    struct End {
        QString made;
        Status status;
    };
    const auto end = std::make_shared<End>();
    run(
        folder,
        text,
        [operation = std::move(operation), end, control = task->control()]() -> Status {
            const Result<QString> result = operation(control);
            if (!result) {
                end->status = fail(result.error());
            } else {
                end->made = *result;
            }
            return end->status;
        },
        [this, task, progress, end, text, folder, finished = std::move(finished)] {
            tellEnd(text, end->made.isEmpty() ? folder : end->made, end->status);
            task->deleteLater();
            progress->deleteLater();
            if (!end->made.isEmpty()) {
                m_wanted = end->made;
                m_monitor->refresh();
            }
            if (finished) {
                finished();
            }
        });
}

QStringList MainWindow::takenNames() const
{
    QStringList names;
    for (const VmEntry &entry : m_monitor->snapshot().entries) {
        if (entry.vm.config) {
            names.append(entry.vm.config->name);
        }
    }
    return names;
}

void MainWindow::cloneVm()
{
    const VmEntry *entry = selected();
    if (entry == nullptr || !entry->vm.config) {
        return;
    }
    const QString folder = entry->vm.folder;
    withAgreement(folder,
                  i18nc("state of a virtual machine", "Reading"),
                  isTemplate(*entry) ? i18nc("@action:button", "Agree and Continue") : i18nc("@action:button", "Agree and Clone"),
                  u"edit-copy"_s,
                  [this, vm = entry->vm] {
                      auto *dialog = new CloneDialog(vm, VmCopy::preview(vm), takenNames(), this);
                      dialog->setAttribute(Qt::WA_DeleteOnClose);
                      connect(dialog, &QDialog::accepted, this, [this, dialog, vm] {
                          const VmCopy::CloneRequest request = dialog->request();
                          const QString name = vm.validConfig().name;
                          runCopy(vm.folder,
                                  vm.validConfig().isTemplate ? i18n("Making %1…", request.name) : i18n("Cloning %1…", name),
                                  [vm, request](const TaskControl &control) {
                                      return VmCopy::clone(vm, request, control);
                                  });
                      });
                      dialog->open();
                  });
}

void MainWindow::makeTemplate()
{
    const VmEntry *entry = selected();
    if (entry == nullptr || !entry->vm.config) {
        return;
    }
    struct Known {
        QStringList advice;
        bool isWindows = false;
    };
    const bool running = entry->state() != VmState::Stopped;
    runInBackground(
        this,
        [vm = entry->vm] {
            return Known{Templates::advice(vm), Templates::isWindows(vm.validConfig())};
        },
        [this, vm = entry->vm, running](const Known &known) {
            askForTemplate(vm, known.advice, running, known.isWindows);
        });
}

void MainWindow::askForTemplate(const KnownVm &vm, const QStringList &advice, bool running, bool isWindows)
{
    // Everything a copy gets is said first; what to do about it is up to the user (TPL-5).
    auto *dialog = new QDialog(this);
    dialog->setObjectName("maketemplate"_L1);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(i18nc("@title:window", "Make a Template of %1", vm.validConfig().name));
    auto *layout = new QVBoxLayout(dialog);
    const auto addText = [dialog, layout](const QString &text) {
        auto *label = new QLabel(text, dialog);
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setMinimumWidth(label->fontMetrics().averageCharWidth() * 80);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        layout->addWidget(label);
    };
    addText(i18n("A template is there to make virtual machines from. It cannot be started or changed until you turn it back into a virtual machine."));
    for (const QString &text : advice) {
        addText(text);
    }
    const bool sysprep = running && isWindows;
    if (sysprep) {
        addText(
            i18n("The application can run sysprep for you now, through the QEMU guest agent. It removes what makes this installation unique and turns "
                 "Microsoft Windows off, which takes some minutes. Save your work in it first."));
    } else if (running) {
        addText(i18n("The virtual machine is running. Do what is needed in it, shut it down, and choose this again."));
    } else {
        addText(i18n("The application changes nothing inside the guest. To do any of this first, cancel and start the virtual machine."));
    }
    layout->addStretch();
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
    QPushButton *make = buttons->button(QDialogButtonBox::Ok);
    make->setText(sysprep ? i18nc("@action:button", "Run sysprep and Make a Template") : i18nc("@action:button", "Make a Template"));
    make->setIcon(QIcon::fromTheme(u"document-duplicate"_s));
    make->setEnabled(sysprep || !running);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    connect(dialog, &QDialog::accepted, this, [this, vm, sysprep] {
        if (!sysprep) {
            run(vm.folder, i18nc("state of a virtual machine", "Becoming a template"), [vm] {
                return Templates::change(vm, true);
            });
            return;
        }
        runCopy(vm.folder, i18n("Preparing %1 with sysprep…", vm.validConfig().name), [vm](const TaskControl &control) -> Result<QString> {
            const Status made = Templates::prepareAndChange(vm, control);
            return made ? Result<QString>(vm.folder) : fail(made.error());
        });
    });
    dialog->open();
}

void MainWindow::undoTemplate()
{
    const VmEntry *entry = selected();
    if (entry == nullptr || !entry->vm.config) {
        return;
    }
    run(entry->vm.folder, i18nc("state of a virtual machine", "Becoming a virtual machine"), [vm = entry->vm] {
        return Templates::change(vm, false);
    });
}

void MainWindow::typeTextInto(const VmEntry &entry, QWidget *parent)
{
    const KnownVm vm = entry.vm;
    auto *dialog = new TypeTextDialog(
        vm.validConfig().name,
        vm.validConfig().input.keyboardLayout,
        [vm](const QList<KeyPress> &presses, const TaskControl &control) {
            return GuestControl::typeKeys(vm, presses, control);
        },
        parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &TypeTextDialog::layoutUsed, this, [this, vm](const QString &layoutId) {
        if (layoutId == vm.validConfig().input.keyboardLayout) {
            return;
        }
        runInBackground(
            this,
            [folder = vm.folder, layoutId]() -> Status {
                Result<VmConfig> present = VmStore::load(folder);
                if (!present) {
                    return fail(present.error());
                }
                present->input.keyboardLayout = layoutId;
                return VmStore::save(folder, *present);
            },
            [this](const Status &saved) {
                // The text arrived all the same. It only has to be chosen again next time.
                if (!saved) {
                    statusBar()->showMessage(saved.error().message, 10000);
                }
                m_monitor->refresh();
            });
    });
    dialog->open();
}

void MainWindow::importVm()
{
    const QString file = QFileDialog::getOpenFileName(
        this,
        i18nc("@title:window", "Import Virtual Machine"),
        QStandardPaths::writableLocation(QStandardPaths::HomeLocation),
        i18nc("@item:inlistbox file type", "Virtual machines (*%1 *.vbox *.ova *.ovf *.vmx *.vmcx *.xml)", QString(VmExport::FileSuffix)));
    if (!file.isEmpty()) {
        importFile(file);
    }
}

void MainWindow::importFile(const QString &file)
{
    struct Look {
        VmImport::Preview preview;
        QString location;
    };
    const auto look = std::make_shared<std::optional<Look>>();
    m_isOpening = true;
    run(
        file,
        i18nc("state of a virtual machine", "Reading"),
        [file, look]() -> Status {
            const Result<Inventory> inventory = Inventory::load();
            const Result<VmImport::Preview> preview = VmImport::inspect(file);
            if (!inventory || !preview) {
                return fail(preview ? inventory.error() : preview.error());
            }
            const QString location = inventory->defaultLocation();
            if (!QDir().mkpath(location)) {
                return fail(ErrorCode::Io, i18n("Cannot create the folder %1. Check that the location exists and is writable.", location));
            }
            *look = Look{*preview, location};
            return {};
        },
        [this, file, look] {
            m_isOpening = false;
            if (!look->has_value()) {
                return;
            }
            auto *dialog = new ImportDialog(file,
                                            (*look)->preview,
                                            (*look)->preview.isGroup ? m_monitor->snapshot().groups.names() : takenNames(),
                                            (*look)->location,
                                            this);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            connect(dialog, &QDialog::accepted, this, [this, dialog] {
                const VmImport::Request request = dialog->request();
                runCopy(request.file, i18n("Importing %1…", request.name), [request](const TaskControl &control) {
                    return VmImport::run(request, control);
                });
            });
            dialog->open();
        });
}

void MainWindow::showDiskImages()
{
    if (const VmEntry *entry = selected(); entry != nullptr && entry->vm.config) {
        const KnownVm vm = entry->vm;
        withAgreement(vm.folder, i18nc("state of a virtual machine", "Reading"), i18nc("@action:button", "Agree"), u"dialog-ok"_s, [this, vm] {
            openDiskImages(vm, {});
        });
    }
}

void MainWindow::openDiskImages(const KnownVm &vm, const QString &result)
{
    const auto rows = std::make_shared<QList<DiskFilesDialog::Row>>();
    run(
        vm.folder,
        i18nc("state of a virtual machine", "Reading"),
        [vm, rows]() -> Status {
            const Result<VmConfig> config = VmStore::load(vm.folder);
            if (!config) {
                return fail(config.error());
            }
            for (const DiskConfig &disk : config->disks) {
                const Result<DiskFiles::Usage> usage = DiskFiles::usage(vm, disk);
                if (!usage) {
                    rows->clear();
                    return fail(usage.error());
                }
                rows->append({disk.id, *usage});
            }
            return {};
        },
        [this, vm, rows, result] {
            if (rows->isEmpty()) {
                return;
            }
            auto *dialog = new DiskFilesDialog(vm.validConfig().name, *rows, result, this);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            // The list comes back with the new sizes.
            using Work = std::function<Result<DiskFiles::Outcome>(const TaskControl &)>;
            const auto start = [this, vm](const QString &diskId, const Work &work) {
                const auto outcome = std::make_shared<std::optional<DiskFiles::Outcome>>();
                runCopy(
                    vm.folder,
                    i18n("Copying and comparing %1 of %2…", diskId, vm.validConfig().name),
                    [vm, work, outcome](const TaskControl &control) -> Result<QString> {
                        const Result<DiskFiles::Outcome> done = work(control);
                        if (!done) {
                            return fail(done.error());
                        }
                        *outcome = *done;
                        return vm.folder;
                    },
                    [this, vm, diskId, outcome] {
                        if (*outcome) {
                            const KFormat format;
                            openDiskImages(vm,
                                           i18n("%1 took %2 and takes %3 now.",
                                                diskId,
                                                format.formatByteSize(static_cast<double>((*outcome)->usedBefore)),
                                                format.formatByteSize(static_cast<double>((*outcome)->usedAfter))));
                        }
                    });
            };
            connect(dialog, &DiskFilesDialog::compactWanted, this, [vm, start](const QString &diskId) {
                start(diskId, [vm, diskId](const TaskControl &control) {
                    return DiskFiles::compact(vm, diskId, control);
                });
            });
            connect(dialog, &DiskFilesDialog::moveWanted, this, [vm, start](const QString &diskId, const QString &folder) {
                start(diskId, [vm, diskId, folder](const TaskControl &control) {
                    return DiskFiles::move(vm, diskId, folder, control);
                });
            });
            dialog->open();
        });
}

void MainWindow::endInstallation()
{
    const VmEntry *entry = selected();
    if (entry == nullptr || !entry->vm.config) {
        return;
    }
    run(entry->vm.folder, i18nc("state of a virtual machine", "Taking the CDs out"), [vm = entry->vm] {
        return UnattendedInstall::finish(vm);
    });
}

/// Puts a disc for the first start into a VM that is off.
void MainWindow::putFirstStart(const KnownVm &vm, const Result<QByteArray> &disc)
{
    const auto put = [&]() -> Status {
        if (!disc) {
            return fail(disc.error());
        }
        Result<VmConfig> config = VmStore::load(vm.folder);
        if (!config) {
            return fail(config.error());
        }
        if (VmManager::isRunningFromFolder(vm)) {
            return fail(ErrorCode::WrongState, i18n("%1 is running. Stop it first.", config->name));
        }
        const Status prepared = FirstStart::prepareDisc(vm.folder, *config, *disc);
        return prepared ? VmStore::save(vm.folder, *config) : prepared;
    };
    if (const Status done = put(); !done) {
        Messages::showError(this, done.error());
    }
}

void MainWindow::firstStart()
{
    const VmEntry *entry = selected();
    if (entry == nullptr || !entry->vm.config) {
        return;
    }
    const KnownVm vm = entry->vm;
    const bool pending = FirstStart::isPending(vm.folder);
    const auto open = [this, &vm](auto *dialog, const auto &disc) {
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(dialog, &std::remove_pointer_t<decltype(dialog)>::takeOutRequested, this, [this, vm] {
            if (const Status taken = FirstStart::takeOut(vm); !taken) {
                Messages::showError(this, taken.error());
            }
        });
        connect(dialog, &QDialog::accepted, this, [this, vm, disc] {
            putFirstStart(vm, disc());
        });
        dialog->open();
    };
    const Appliance *appliance = Appliances::find(vm.config->os);
    if (appliance != nullptr && appliance->firstConfig == Appliance::FirstConfig::FortiGate) {
        auto *dialog = new FortiGateStartDialog(vm.config->name, pending, this);
        open(dialog, [dialog] {
            return dialog->data().disc();
        });
        return;
    }
    auto *dialog = new FirstStartDialog(vm.config->name, pending, this);
    open(dialog, [dialog, config = *vm.config] {
        const Result<FirstStartData> entered = dialog->data();
        return entered ? FirstStart::discFor(config, *entered) : fail(entered.error());
    });
}

void MainWindow::runInGuest()
{
    const VmEntry *entry = selected();
    if (entry == nullptr || !entry->vm.config) {
        return;
    }
    auto *dialog = new GuestCommandDialog(
        entry->vm.config->name,
        [vm = entry->vm](const QString &line, const TaskControl &control) {
            return GuestCommand::runLine(vm, line, control);
        },
        this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->show();
}

void MainWindow::openViewer()
{
    const VmEntry *entry = selected();
    if (entry == nullptr || !entry->vm.config) {
        return;
    }
    if (const Status opened = OtherViewer::open(entry->vm); !opened) {
        Messages::showError(this, opened.error());
    }
}

void MainWindow::exportVm()
{
    const VmEntry *entry = selected();
    if (entry == nullptr || !entry->vm.config) {
        return;
    }
    withAgreement(entry->vm.folder,
                  i18nc("state of a virtual machine", "Reading"),
                  i18nc("@action:button", "Agree and Export"),
                  u"document-export"_s,
                  [this, vm = entry->vm] {
                      const auto choose = [this, vm] {
                          const QString suffix = VmExport::FileSuffix;
                          QString file = QFileDialog::getSaveFileName(
                              this,
                              i18nc("@title:window", "Export %1", vm.validConfig().name),
                              QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath(vm.validConfig().name + suffix),
                              i18nc("@item:inlistbox file type", "Exported virtual machines (*%1)", suffix));
                          if (file.isEmpty()) {
                              return;
                          }
                          runCopy(vm.folder, i18n("Exporting %1…", vm.validConfig().name), [vm, file](const TaskControl &control) -> Result<QString> {
                              const Status done = VmExport::exportTo(vm, file, control);
                              return done ? Result<QString>(vm.folder) : fail(done.error());
                          });
                      };
                      const QStringList left = VmExport::leftOut(vm);
                      const QString text =
                          i18n("The file gets the settings, the disks and the secrets of the TPM. Keep it as safe as the virtual machine itself.")
                          + (left.isEmpty() ? QString() : u"\n\n"_s + i18n("Not in the file:") + u'\n' + left.join(u'\n'));
                      auto *note = new KMessageDialog(KMessageDialog::QuestionTwoActions, Messages::asRichText(text), this);
                      note->setAttribute(Qt::WA_DeleteOnClose);
                      note->setWindowTitle(i18nc("@title:window", "Export %1", vm.validConfig().name));
                      note->setButtons(KGuiItem(i18nc("@action:button", "Choose File…"), u"document-export"_s), KStandardGuiItem::cancel());
                      connect(note, &QDialog::finished, this, [choose](int answer) {
                          if (answer == KMessageDialog::PrimaryAction) {
                              choose();
                          }
                      });
                      note->open();
                  });
}

QList<KnownVm> MainWindow::allVms()
{
    Result<Inventory> inventory = Inventory::load();
    return inventory ? std::move(inventory->discovery.vms) : QList<KnownVm>();
}

Status MainWindow::startIn(const QString &folder, VmControl::Keep keep)
{
    const QList<KnownVm> all = allVms();
    const auto vm = std::ranges::find(all, folder, &KnownVm::folder);
    if (vm == all.cend() || !vm->usable()) {
        return fail(ErrorCode::NotFound, i18n("The virtual machine in %1 cannot be used any more.", folder));
    }
    return VmControl::start(*vm, all, {}, keep);
}

void MainWindow::startAgreed(const QString &folder, VmControl::Keep keep)
{
    run(folder, i18nc("state of a virtual machine", "Starting"), [folder, keep] {
        return startIn(folder, keep);
    });
}

void MainWindow::fillUsbMenu()
{
    QMenu *menu = m_usbMenu->menu();
    menu->clear();
    const VmEntry *entry = selected();
    if (entry == nullptr || !entry->vm.config) {
        return;
    }
    const VmConfig config = *entry->vm.config;
    const Result<QString> runtimeDir = Paths::runtimeDir(config.uuid);
    const UsbControl::State state = runtimeDir ? UsbControl::State::load(*runtimeDir).value_or(UsbControl::State{}) : UsbControl::State{};
    const HostUse::Source source = HostUse::thisComputer();
    const HostUse::State use = HostUse::read(source);
    const QList<UsbDevices::Device> devices = UsbDevices::read(source);
    for (const UsbDevices::Device &device : devices) {
        // An ampersand in a name is no shortcut.
        QAction *action = menu->addAction(QIcon::fromTheme(u"drive-removable-media-usb"_s), UsbDevices::title(device).replace(u'&', u"&&"_s));
        action->setCheckable(true);
        action->setData(device.port);
        const bool attached = std::ranges::contains(state.devices, device.node, &UsbControl::Attached::node);
        action->setChecked(attached);
        const QString other = attached ? QString() : UsbControl::holder(device);
        const QString reason = !other.isEmpty() ? i18n("The virtual machine %1 has it.", other) : attached ? QString() : UsbDevices::inUse(device, use);
        action->setEnabled(reason.isEmpty());
        action->setToolTip(reason.isEmpty() ? i18nc("@info:tooltip", "Port %1", device.port) : reason);
        connect(action, &QAction::triggered, this, [this, config, device, folder = entry->vm.folder](bool on) {
            if (on) {
                connectUsb(config, device);
                return;
            }
            run(folder, i18nc("state of a virtual machine", "Giving back a USB device"), [config, device] {
                return UsbControl::release(config, device.port);
            });
        });
    }
    if (devices.isEmpty()) {
        menu->addAction(i18nc("@action:inmenu", "No USB devices are plugged in"))->setEnabled(false);
    }
}

void MainWindow::fillCaptureMenu()
{
    QMenu *menu = m_captureMenu->menu();
    menu->clear();
    const VmEntry *entry = selected();
    if (entry == nullptr || !entry->vm.config || !entry->status) {
        return;
    }
    const VmEntry vm = *entry;
    const QUuid uuid = vm.vm.config->uuid;
    const Result<QString> runtimeDir = Paths::runtimeDir(uuid);
    const Result<RunningConfig> running = runtimeDir ? RunningConfig::load(*runtimeDir) : fail(runtimeDir.error());
    const QList<NicConfig> nics = running ? running->config.nics : QList<NicConfig>();
    for (const NicConfig &nic : nics) {
        const QString connection = nic.backend == NicBackend::None ? i18n("Not connected") : connectionText(VmManager::linkOf(nic));
        QAction *action = menu->addAction(i18nc("@action:inmenu %1 is a network card, %2 its connection", "%1: %2", nic.id, connection).replace(u'&', u"&&"_s));
        action->setCheckable(true);
        action->setData(nic.id);
        const auto capture = std::ranges::find_if(vm.status->captures, [&nic](const Capture::State &state) {
            return state.nic == nic.id && state.ended.isEmpty();
        });
        const bool active = capture != vm.status->captures.end();
        action->setChecked(active);
        action->setEnabled(nic.backend != NicBackend::None);
        action->setToolTip(active ? i18nc("@info:tooltip", "Goes to %1. Click to end it.", capture->file) : i18nc("@info:tooltip", "Start a capture"));
        connect(action, &QAction::triggered, this, [this, vm, nic](bool on) {
            setCapture(vm, nic, on);
        });
    }
    if (nics.isEmpty()) {
        menu->addAction(i18nc("@action:inmenu", "It has no network cards"))->setEnabled(false);
    }
    menu->addSeparator();
    const QString folder = QDir(vm.vm.folder).filePath(u"captures"_s);
    QAction *open = menu->addAction(QIcon::fromTheme(u"document-open-folder"_s), i18nc("@action:inmenu", "Open Folder with Captures"));
    open->setEnabled(QFileInfo(folder).isDir());
    connect(open, &QAction::triggered, this, [this, folder] {
        openUrl(folder, u"inode/directory"_s);
    });
}

void MainWindow::setCapture(const VmEntry &entry, const NicConfig &nic, bool on)
{
    if (!on) {
        run(entry.vm.folder, i18nc("state of a virtual machine", "Ending the capture"), [uuid = entry.vm.validConfig().uuid, id = nic.id]() -> Status {
            const Result<Capture::State> stopped = Capture::stop(uuid, id);
            return stopped ? Status() : fail(stopped.error());
        });
    } else if (Capture::goesAroundQemu(nic)) {
        offerCaptureLater(entry, nic.id);
    } else {
        startCapture(entry, nic.id);
    }
}

void MainWindow::startCapture(const VmEntry &entry, const QString &nic)
{
    auto *dialog = new CaptureDialog(nic, Capture::defaultFile(entry.vm.folder, nic), this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &QDialog::accepted, this, [this, dialog, nic, folder = entry.vm.folder, uuid = entry.vm.validConfig().uuid] {
        run(folder, i18nc("state of a virtual machine", "Starting the capture"), [uuid, nic, file = dialog->file(), size = dialog->maxBytes()] {
            return Capture::start(uuid, nic, file, size);
        });
    });
    dialog->open();
}

void MainWindow::offerCaptureLater(const VmEntry &entry, const QString &nic)
{
    const VmConfig config = entry.vm.validConfig();
    const auto saved = std::ranges::find(config.nics, nic, &NicConfig::id);
    const QString why = i18n("The kernel moves the traffic of %1 itself (vhost-net), so there is nothing to capture for QEMU.", nic);
    if (saved != config.nics.end() && !saved->vhost) {
        Messages::showInformation(this,
                                  i18nc("@title:window", "Capture Network Traffic"),
                                  why + u' ' + i18n("That is turned off from the next start. Shut the virtual machine down and start it again."));
        return;
    }
    auto *question =
        new KMessageDialog(KMessageDialog::QuestionTwoActions,
                           Messages::asRichText(why + u"\n\n"_s + i18n("Turn that off for this card from the next start? The card is then a little slower.")),
                           this);
    question->setAttribute(Qt::WA_DeleteOnClose);
    question->setWindowTitle(i18nc("@title:window", "Capture Network Traffic"));
    question->setButtons(KGuiItem(i18nc("@action:button", "Turn Off From the Next Start"), u"network-wired"_s), KStandardGuiItem::cancel());
    connect(question, &QDialog::finished, this, [this, nic, folder = entry.vm.folder](int answer) {
        if (answer != KMessageDialog::PrimaryAction) {
            return;
        }
        run(folder, i18nc("state of a virtual machine", "Changing"), [folder, nic]() -> Status {
            Result<VmConfig> config = VmStore::load(folder);
            if (!config) {
                return fail(config.error());
            }
            const auto card = std::ranges::find(config->nics, nic, &NicConfig::id);
            if (card == config->nics.end()) {
                return fail(ErrorCode::NotFound, i18n("There is no network card named %1.", nic));
            }
            card->vhost = false;
            return VmStore::save(folder, *config);
        });
    });
    question->open();
}

void MainWindow::connectUsb(const VmConfig &config, const UsbDevices::Device &device)
{
    const auto attach = [this, config, device, folder = m_current] {
        run(folder, i18nc("state of a virtual machine", "Connecting a USB device"), [config, device] {
            return UsbControl::attach(config, device);
        });
    };
    if (const QString consequence = UsbDevices::consequence(device); !consequence.isEmpty()) {
        Messages::askDangerous(this,
                               i18nc("@title:window", "Connect a USB Device"),
                               consequence,
                               i18nc("@action:button", "Connect"),
                               u"drive-removable-media-usb"_s,
                               attach);
        return;
    }
    attach();
}

void MainWindow::shutDown()
{
    if (const VmListModel::Group *group = m_model->groupAt(m_model->indexOf(m_current))) {
        runGroup(group->name, m_model->membersOf(*group), false);
        return;
    }
    if (const VmEntry *entry = selected()) {
        shutDownVm(*entry);
    }
}

void MainWindow::shutDownVm(const VmEntry &entry)
{
    run(entry.vm.folder, i18nc("state of a virtual machine", "Shutting down"), [vm = entry.vm] {
        return VmControl::stop(vm, false);
    });
}

void MainWindow::pauseVm(const VmEntry &entry)
{
    run(entry.vm.folder, i18nc("state of a virtual machine", "Pausing"), [vm = entry.vm] {
        return VmControl::pause(vm);
    });
}

void MainWindow::resumeVm(const VmEntry &entry)
{
    run(entry.vm.folder, i18nc("state of a virtual machine", "Resuming"), [vm = entry.vm] {
        return VmControl::resume(vm);
    });
}

void MainWindow::setTray(TrayIcon *tray)
{
    m_tray = tray;
    m_tray->setEntries(m_monitor->snapshot().entries);
    connect(m_tray, &TrayIcon::availableChanged, this, &MainWindow::followTray);
    connect(m_tray, &TrayIcon::activated, this, [this] {
        if (isVisible() && isActiveWindow()) {
            close();
        } else {
            present();
        }
    });
    connect(m_tray, &TrayIcon::showRequested, this, &MainWindow::present);
    connect(m_tray, &TrayIcon::quitRequested, this, &MainWindow::quit);
    connect(m_tray, &TrayIcon::openRequested, this, [this](const QString &folder) {
        selectVm(folder);
        present();
    });
    connect(m_tray, &TrayIcon::startRequested, this, [this](const QString &folder) {
        // What it asks or reports belongs to a window.
        selectVm(folder);
        present();
        startFolder(folder);
    });
    const auto onEntry = [this](void (MainWindow::*what)(const VmEntry &)) {
        return [this, what](const QString &folder) {
            // The menu can be older than the state.
            const VmEntry *entry = m_monitor->find(folder);
            if (entry != nullptr && isReady(*entry)) {
                (this->*what)(*entry);
            }
        };
    };
    connect(m_tray, &TrayIcon::shutDownRequested, this, onEntry(&MainWindow::shutDownVm));
    connect(m_tray, &TrayIcon::pauseRequested, this, onEntry(&MainWindow::pauseVm));
    connect(m_tray, &TrayIcon::resumeRequested, this, onEntry(&MainWindow::resumeVm));
    followTray();
}

void MainWindow::setNotifier(Notifier *notifier)
{
    m_notifier = notifier;
    connect(m_notifier, &Notifier::openRequested, this, [this](const QString &folder) {
        if (!folder.isEmpty()) {
            selectVm(folder);
        }
        present();
    });
}

void MainWindow::tellEnd(const QString &task, const QString &folder, const Status &result)
{
    if (m_notifier == nullptr || QApplication::activeWindow() != nullptr || (!result && result.error().code == ErrorCode::Cancelled)) {
        return;
    }
    // Without the dots that say that it is going on. What went wrong is in the window: it can name files (NOTE-5).
    QString name = task;
    name.remove(u'…');
    m_notifier->tell({.kind = result ? Notification::Kind::TaskDone : Notification::Kind::TaskFailed,
                      .title = result ? i18nc("@title of a notification", "Finished") : i18nc("@title of a notification", "It did not work"),
                      .text = name,
                      .folder = folder});
}

void MainWindow::followTray()
{
    QGuiApplication::setQuitOnLastWindowClosed(!m_tray->isAvailable());
    if (!m_tray->isAvailable() && !isVisible() && !m_quitting) {
        show();
    }
}

void MainWindow::present()
{
    show();
    if (isMinimized()) {
        setWindowState(windowState() & ~Qt::WindowMinimized);
    }
    raise();
    KWindowSystem::activateWindow(windowHandle());
}

void MainWindow::quit()
{
    m_quitting = true;
    QCoreApplication::quit();
    // Still here afterwards when a window refused, such as the wizard that is making a disk.
    QTimer::singleShot(0, this, [this] {
        m_quitting = false;
    });
}

bool MainWindow::queryClose()
{
    if (m_quitting || m_tray == nullptr || !m_tray->isAvailable() || qApp->isSavingSession()) {
        return true;
    }
    if (KConfigGroup config = windowConfig(); !config.readEntry("TrayExplained", false)) {
        // Not a dialog: when the user logs out, nobody answers it (TRAY-5).
        m_tray->say(
            i18nc("@title", "Still running"),
            i18n("Virtual Machines stays in the system tray. To end it, choose Quit in the menu of its icon. Virtual machines that run go on either way."));
        config.writeEntry("TrayExplained", true);
    }
    hide();
    return false;
}

void MainWindow::powerOff()
{
    const VmEntry *entry = selected();
    if (entry == nullptr) {
        return;
    }
    Messages::askDangerous(this,
                           i18nc("@title:window", "Power Off"),
                           i18n("Power off %1? The guest does not get the chance to save anything.", displayName(*entry)),
                           i18nc("@action:button", "Power Off"),
                           u"process-stop"_s,
                           [this, vm = entry->vm] {
                               run(vm.folder, i18nc("state of a virtual machine", "Powering off"), [vm] {
                                   return VmControl::stop(vm, true);
                               });
                           });
}

void MainWindow::pause()
{
    if (const VmEntry *entry = selected()) {
        pauseVm(*entry);
    }
}

void MainWindow::resume()
{
    if (const VmEntry *entry = selected()) {
        resumeVm(*entry);
    }
}

void MainWindow::reset()
{
    const VmEntry *entry = selected();
    if (entry == nullptr) {
        return;
    }
    Messages::askDangerous(this,
                           i18nc("@title:window", "Reset"),
                           i18n("Reset %1? It starts again at once, without the chance to save anything.", displayName(*entry)),
                           i18nc("@action:button", "Reset"),
                           u"system-reboot"_s,
                           [this, vm = entry->vm] {
                               run(vm.folder, i18nc("state of a virtual machine", "Resetting"), [vm] {
                                   return VmControl::reset(vm);
                               });
                           });
}

void MainWindow::editSettings()
{
    openSettings();
}

SettingsDialog *MainWindow::openSettings()
{
    const VmEntry *entry = selected();
    if (entry == nullptr || !entry->vm.config) {
        return nullptr;
    }
    QSet<QString> macs;
    QSet<qint64> numbers;
    for (const VmEntry &other : m_monitor->snapshot().entries) {
        if (other.vm.config) {
            if (&other != entry) {
                numbers.insert(other.vm.config->vsock.number);
            }
            for (const NicConfig &nic : other.vm.config->nics) {
                macs.insert(nic.mac);
            }
        }
    }
    KnownVm vm = entry->vm;
    // The list can be a moment behind, and settings that start from an older state cannot be saved. One small file.
    if (Result<VmConfig> present = VmStore::load(vm.folder)) {
        vm.config = std::move(*present);
    }
    auto *dialog = new SettingsDialog(vm, entry->state() != VmState::Stopped, macs, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setTakenVsockNumbers(numbers);
    connect(dialog, &SettingsDialog::saved, m_monitor, &VmMonitor::refresh);
    dialog->open();
    return dialog;
}

void MainWindow::changeGroups(const std::function<Status(Groups &)> &edit)
{
    // Short: one small file.
    if (const Status changed = Groups::change(edit); !changed) {
        Messages::showError(this, changed.error());
    }
    m_monitor->refresh();
}

void MainWindow::setGroup(const QUuid &vm, const QString &group)
{
    changeGroups([&vm, &group](Groups &groups) {
        return groups.assign(vm, group);
    });
}

void MainWindow::askNewGroup(const QUuid &vm)
{
    auto *dialog = new QInputDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName("newgroup"_L1);
    dialog->setWindowTitle(i18nc("@title:window", "New Group"));
    dialog->setLabelText(i18nc("@label:textbox", "Name of the group:"));
    connect(dialog, &QInputDialog::textValueSelected, this, [this, vm](const QString &text) {
        if (!text.trimmed().isEmpty()) {
            setGroup(vm, text.trimmed());
        }
    });
    dialog->open();
}

void MainWindow::renameGroup(const QString &group)
{
    auto *dialog = new QInputDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName("renamegroup"_L1);
    dialog->setWindowTitle(i18nc("@title:window", "Rename Group"));
    dialog->setLabelText(i18nc("@label:textbox", "New name:"));
    dialog->setTextValue(group);
    connect(dialog, &QInputDialog::textValueSelected, this, [this, group](const QString &text) {
        const QString name = text.trimmed();
        if (m_collapsed.removeAll(group) > 0) {
            m_collapsed.append(name);
        }
        m_wanted = VmListModel::groupPath(name);
        changeGroups([&group, &name](Groups &groups) {
            return groups.rename(group, name);
        });
    });
    dialog->open();
}

void MainWindow::fillGroupMenu()
{
    QMenu *menu = m_groupMenu->menu();
    menu->clear();
    if (const QString group = selectedGroup(); !group.isEmpty()) {
        connect(menu->addAction(QIcon::fromTheme(u"edit-rename"_s), i18nc("@action:inmenu", "Rename…")), &QAction::triggered, this, [this, group] {
            renameGroup(group);
        });
        QAction *order = menu->addAction(QIcon::fromTheme(u"view-sort"_s), i18nc("@action:inmenu", "Order of Starting…"));
        order->setObjectName("group_order"_L1);
        connect(order, &QAction::triggered, this, [this, group] {
            orderGroup(group);
        });
        QAction *send = menu->addAction(QIcon::fromTheme(u"document-export"_s), i18nc("@action:inmenu", "Export…"));
        send->setObjectName("group_export"_L1);
        connect(send, &QAction::triggered, this, [this, group] {
            exportGroup(group);
        });
        QAction *dissolve = menu->addAction(QIcon::fromTheme(u"list-remove"_s), i18nc("@action:inmenu removes a group, not what is in it", "Dissolve Group"));
        dissolve->setToolTip(i18nc("@info:tooltip", "The virtual machines stay"));
        connect(dissolve, &QAction::triggered, this, [this, group] {
            changeGroups([&group](Groups &groups) {
                return groups.dissolve(group);
            });
        });
        return;
    }
    const VmEntry *entry = selected();
    if (entry == nullptr || !entry->vm.config) {
        return;
    }
    const QUuid vm = entry->vm.config->uuid;
    const Groups &groups = m_monitor->snapshot().groups;
    const QString present = groups.groupOf(vm);
    auto *choice = new QActionGroup(menu);
    connect(menu, &QMenu::aboutToHide, choice, &QObject::deleteLater);
    const auto add = [this, menu, choice, vm, present](const QString &text, const QString &group) {
        // The name comes from the user and can have an ampersand.
        QAction *action = menu->addAction(QString(text).replace(u'&', u"&&"_s));
        action->setCheckable(true);
        action->setChecked(group == present);
        choice->addAction(action);
        connect(action, &QAction::triggered, this, [this, vm, group] {
            setGroup(vm, group);
        });
    };
    add(i18nc("@action:inmenu", "No Group"), {});
    const QStringList names = groups.names();
    for (const QString &name : names) {
        add(name, name);
    }
    menu->addSeparator();
    connect(menu->addAction(QIcon::fromTheme(u"folder-new"_s), i18nc("@action:inmenu", "New Group…")), &QAction::triggered, this, [this, vm] {
        askNewGroup(vm);
    });
}

void MainWindow::rename()
{
    if (const QString group = selectedGroup(); !group.isEmpty()) {
        renameGroup(group);
        return;
    }
    const VmEntry *entry = selected();
    if (entry == nullptr || !entry->vm.config) {
        return;
    }
    auto *dialog = new QInputDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(i18nc("@title:window", "Rename"));
    dialog->setLabelText(i18nc("@label:textbox", "New name:"));
    dialog->setTextValue(entry->vm.config->name);
    connect(dialog, &QInputDialog::textValueSelected, this, [this, vm = entry->vm](const QString &text) {
        const QString name = text.trimmed();
        if (name == vm.validConfig().name) {
            return;
        }
        run(vm.folder, i18nc("state of a virtual machine", "Renaming"), [vm, name]() -> Status {
            const Result<QString> folder = VmManager::rename(vm, name);
            return folder ? Status() : fail(folder.error());
        });
        // The folder is renamed along when it carried the old name.
        m_wanted = QDir(QFileInfo(vm.folder).path()).filePath(name);
    });
    dialog->open();
}

void MainWindow::deleteVm()
{
    const VmEntry *entry = selected();
    if (entry == nullptr) {
        return;
    }
    const KnownVm vm = entry->vm;
    if (vm.config && vm.config->lifecycle.isProtected) {
        Messages::showError(this, Error{ErrorCode::WrongState, VmManager::protectedText(vm.config->name), {}});
        return;
    }
    auto *dialog = new KMessageDialog(KMessageDialog::WarningContinueCancel,
                                      Messages::asRichText(i18n("Delete %1? This cannot be undone.\n\nFolder: %2", displayName(*entry), vm.folder)),
                                      this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setCaption(i18nc("@title:window", "Delete Virtual Machine"));
    dialog->setButtons(KGuiItem(i18nc("@action:button", "Delete"), u"edit-delete"_s), KGuiItem(), KStandardGuiItem::cancel());
    dialog->setDontAskAgainText(i18nc("@option:check", "Keep the disk images"));
    dialog->setDontAskAgainChecked(false);
    connect(dialog, &QDialog::finished, this, [this, dialog, vm](int result) {
        if (result != KMessageDialog::PrimaryAction) {
            return;
        }
        if (vm.config) {
            ScreenPreferences::forget(vm.config->uuid);
        }
        run(vm.folder, i18nc("state of a virtual machine", "Deleting"), [vm, keep = dialog->isDontAskAgainChecked()]() -> Status {
            const Result<bool> removed = VmManager::remove(vm, keep);
            if (!removed) {
                return fail(removed.error());
            }
            // The images that stay still need their password.
            if (!keep && vm.config) {
                Wallet::remove(vm.config->uuid);
            }
            return {};
        });
    });
    dialog->open();
}

void MainWindow::openFolder()
{
    if (m_current.isEmpty()) {
        return;
    }
    openUrl(m_current, u"inode/directory"_s);
}

void MainWindow::openUrl(const QString &path, const QString &mimeType)
{
    auto *job = new KIO::OpenUrlJob(QUrl::fromLocalFile(path), mimeType, this);
    job->setUiDelegate(KIO::createDefaultJobUiDelegate(KJobUiDelegate::AutoHandlingEnabled, this));
    job->start();
}

void MainWindow::saveScreenshot()
{
    // The picture of this moment, not of when a file name was chosen.
    const QImage picture = m_screen->picture().copy();
    const VmEntry *entry = selected();
    if (picture.isNull() || entry == nullptr) {
        return;
    }
    const QString folder = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    const QString name = displayName(*entry) + u' ' + QDateTime::currentDateTime().toString(u"yyyy-MM-dd HH-mm-ss"_s) + u".png"_s;
    auto *dialog = new QFileDialog(this,
                                   i18nc("@title:window", "Save Picture of the Screen"),
                                   QDir(folder).filePath(name),
                                   i18nc("@item:inlistbox file filter", "PNG images (*.png)"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setAcceptMode(QFileDialog::AcceptSave);
    dialog->setDefaultSuffix(u"png"_s);
    connect(dialog, &QFileDialog::fileSelected, this, [this, picture](const QString &file) {
        runInBackground(
            this,
            [picture, file] {
                return picture.save(file, "PNG");
            },
            [this, file](bool saved) {
                if (!saved) {
                    Messages::showError(this, Error{ErrorCode::Io, i18n("Cannot write %1.", file), {}});
                }
            });
    });
    dialog->open();
}

void MainWindow::insertMedium(const QString &driveId)
{
    const VmEntry *entry = selected();
    if (entry == nullptr || !entry->vm.config) {
        return;
    }
    const bool floppy = isFloppy(*entry->vm.config, driveId);
    auto *dialog = new QFileDialog(this,
                                   floppy ? i18nc("@title:window", "Insert Floppy Disk") : i18nc("@title:window", "Insert CD"),
                                   {},
                                   floppy ? i18nc("@item:inlistbox file filter", "Floppy images (*.img *.ima *.vfd *.flp);;All files (*)")
                                          : i18nc("@item:inlistbox file filter", "ISO files (*.iso *.ISO *.img);;All files (*)"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setFileMode(QFileDialog::ExistingFile);
    connect(dialog, &QFileDialog::fileSelected, this, [this, folder = m_current, driveId](const QString &file) {
        changeMedium(folder, driveId, file, false);
    });
    dialog->open();
}

void MainWindow::changeMedium(const QString &folder, const QString &driveId, const QString &file, bool force)
{
    const VmEntry *entry = m_monitor->find(folder);
    if (entry == nullptr || !entry->vm.config) {
        return;
    }
    runInBackground(
        this,
        [vm = entry->vm, driveId, file, force] {
            if (isFloppy(*vm.config, driveId)) {
                // Write-protected when the file is.
                return GuestControl::changeFloppy(vm, driveId, file, !file.isEmpty() && !QFileInfo(file).isWritable());
            }
            return GuestControl::changeCd(vm, driveId, file, force);
        },
        [this, folder, driveId, file, force](const Status &result) {
            m_monitor->refresh();
            if (result) {
                return;
            }
            if (result.error().code != ErrorCode::Busy || force) {
                Messages::showError(this, result.error());
                return;
            }
            Messages::askDangerous(this,
                                   i18nc("@title:window", "CD in Use"),
                                   i18n("The guest has locked the CD drive, so it may still be reading from it. Change the CD anyway?"),
                                   i18nc("@action:button", "Change Anyway"),
                                   u"media-eject"_s,
                                   [this, folder, driveId, file] {
                                       changeMedium(folder, driveId, file, true);
                                   });
        });
}

void MainWindow::giveNewIdentity()
{
    if (const VmEntry *entry = selected()) {
        run(entry->vm.folder, i18nc("state of a virtual machine", "Changing"), [vm = entry->vm]() -> Status {
            const Result<VmConfig> changed = VmManager::newIdentity(vm, {});
            return changed ? Status() : fail(changed.error());
        });
    }
}

void MainWindow::addTablet()
{
    if (const VmEntry *entry = selected()) {
        run(entry->vm.folder, i18nc("state of a virtual machine", "Changing"), [folder = entry->vm.folder] {
            return addTabletTo(folder);
        });
    }
}

Status MainWindow::addTabletTo(const QString &folder)
{
    Result<VmConfig> config = VmStore::load(folder);
    if (!config) {
        return fail(config.error());
    }
    config->input.tablet = true;
    return VmStore::save(folder, *config);
}

void MainWindow::removeLocation(const QString &location)
{
    run(location, i18nc("state of a virtual machine", "Changing"), [location]() -> Status {
        return Registry::change([&location](Registry &registry) {
            return registry.removeLocation(location);
        });
    });
}

void MainWindow::checkHost()
{
    runInBackground(this, &HostCheck::runAll, [this](const QList<CheckResult> &results) {
        showHostProblems(results);
    });
}

void MainWindow::openHostCheck()
{
    if (!m_hostCheck) {
        m_hostCheck = new HostCheckDialog(this);
        m_hostCheck->setAttribute(Qt::WA_DeleteOnClose);
        connect(m_hostCheck, &HostCheckDialog::checked, this, &MainWindow::showHostProblems);
        m_hostCheck->check();
    }
    m_hostCheck->show();
    m_hostCheck->raise();
}

void MainWindow::openManual()
{
    if (!m_manual) {
        m_manual = new ManualWindow;
        m_manual->setAttribute(Qt::WA_DeleteOnClose);
    }
    m_manual->show();
    m_manual->raise();
}

void MainWindow::openNetworkMap()
{
    if (!m_networkMap) {
        m_networkMap = new NetworkMapWindow(m_monitor);
        m_networkMap->setAttribute(Qt::WA_DeleteOnClose);
        connect(m_networkMap, &NetworkMapWindow::vmChanged, m_monitor, &VmMonitor::refresh);
        connect(m_networkMap, &NetworkMapWindow::openRequested, this, [this](const QString &folder) {
            selectVm(folder);
            present();
        });
        connect(m_networkMap, &NetworkMapWindow::startRequested, this, [this](const QString &folder) {
            selectVm(folder);
            startFolder(folder);
        });
        connect(m_networkMap, &NetworkMapWindow::settingsRequested, this, [this](const QString &folder) {
            selectVm(folder);
            present();
            openSettings();
        });
        connect(m_networkMap, &NetworkMapWindow::captureRequested, this, [this](const QString &folder, const QString &nic, bool on) {
            const VmEntry *entry = m_monitor->find(folder);
            if (entry == nullptr || !entry->vm.config) {
                return;
            }
            const auto card = std::ranges::find(entry->vm.config->nics, nic, &NicConfig::id);
            if (card != entry->vm.config->nics.end()) {
                if (on) {
                    present();
                }
                setCapture(*entry, *card, on);
            }
        });
    }
    m_networkMap->show();
    m_networkMap->raise();
    m_networkMap->activateWindow();
}

void MainWindow::showHostProblems(const QList<CheckResult> &results)
{
    QStringList lines;
    bool error = false;
    for (const CheckResult &result : results) {
        if (result.level == CheckLevel::Error || result.level == CheckLevel::Warning) {
            error = error || result.level == CheckLevel::Error;
            lines.append(result.fix.isEmpty() ? result.message : i18nc("a problem, how to solve it", "%1 %2", result.message, result.fix));
        }
    }
    m_hostMessage->setMessageType(error ? KMessageWidget::Error : KMessageWidget::Warning);
    // With more than a few, the dialog is easier to read (POL-1).
    constexpr qsizetype MostLines = 3;
    if (lines.size() > MostLines) {
        lines = {i18np("%1 thing is missing or not in order on this computer.", "%1 things are missing or not in order on this computer.", lines.size())};
    }
    m_hostMessage->setText(Messages::asRichText(lines.join(u'\n')));
    m_hostMessage->setVisible(!lines.isEmpty());
}

} // namespace PlasmaVm
