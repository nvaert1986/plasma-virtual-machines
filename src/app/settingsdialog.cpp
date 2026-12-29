// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "settingsdialog.h"

#include "profile/profile.h"
#include "qemu/commandline.h"

#include "advancedpage.h"
#include "cardsedit.h"
#include "choices.h"
#include "config/forwardspec.h"
#include "config/vmstore.h"
#include "diskoptionsedit.h"
#include "diskpassword.h"
#include "dropdown.h"
#include "formgroups.h"
#include "hints.h"
#include "host/hostcards.h"
#include "host/hostcheck.h"
#include "host/hostnetwork.h"
#include "lifecycle/autostart.h"
#include "lifecycle/guestcontrol.h"
#include "lifecycle/hotplug.h"
#include "linkspage.h"
#include "manage/encrypteddisks.h"
#include "manage/sharedfolders.h"
#include "messages.h"
#include "networklinkedit.h"
#include "osselector.h"
#include "physicaldiskdialog.h"
#include "processorfields.h"
#include "serialportsedit.h"
#include "sharedfoldersedit.h"
#include "sizeedit.h"
#include "snapshot/autosnapshots.h"
#include "storage/diskimport.h"
#include "storage/wallet.h"
#include "taskhandle.h"
#include "usbdevicesedit.h"
#include "util/background.h"
#include "util/paths.h"
#include "wrappedlabel.h"

#include <KFormat>
#include <KIO/OpenFileManagerWindowJob>
#include <KLocalizedString>
#include <KMessageDialog>
#include <KMessageWidget>
#include <KNewPasswordDialog>
#include <KPageWidgetModel>
#include <KStandardGuiItem>

#include <QAbstractItemView>
#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QPlainTextEdit>
#include <QProgressDialog>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr qint64 BytesPerMiB = 1024LL * 1024;
constexpr qint64 DefaultDiskBytes = 20LL * 1024 * BytesPerMiB;
constexpr int IdRole = Qt::UserRole;
/// Position of a port forward in its network card, or -1 for the card itself.
constexpr int ForwardRole = Qt::UserRole + 1;

/// A list with a column of buttons to its right.
/// What a card is connected to, for the list.
QString nicText(const NicConfig &nic)
{
    const QString text = connectionText(VmManager::linkOf(nic));
    return nic.cable ? text : i18nc("network card, %1 is what it is connected to", "%1, cable pulled out", text);
}

QVBoxLayout *listWithButtons(QWidget *page, QWidget *list, const QString &intro)
{
    auto *outer = new QVBoxLayout(page);
    if (!intro.isEmpty()) {
        auto *text = new QLabel(intro, page);
        text->setWordWrap(true);
        outer->addWidget(text);
    }
    auto *row = new QHBoxLayout;
    outer->addLayout(row, 1);
    row->addWidget(list, 1);
    auto *buttons = new QVBoxLayout;
    row->addLayout(buttons);
    return buttons;
}

QPushButton *addButton(QVBoxLayout *layout, const QString &icon, const QString &text, const QString &objectName)
{
    auto *button = new QPushButton(QIcon::fromTheme(icon), text);
    button->setObjectName(objectName);
    layout->addWidget(button);
    return button;
}

/// Fills the menu of a button with the names of @p choices; @p current has the mark.
template<typename Choice, typename Function>
void fillMenu(QMenu *menu, const QList<Choice> &choices, Choice current, QObject *context, const Function &selected)
{
    // Not deleted at once: this is also called while one of its actions is running.
    const QList<QAction *> old = menu->actions();
    for (QAction *action : old) {
        menu->removeAction(action);
        action->deleteLater();
    }
    for (const Choice choice : choices) {
        QAction *action = menu->addAction(Hardware::label(choice));
        action->setCheckable(true);
        action->setChecked(choice == current);
        action->setData(static_cast<int>(choice));
        QObject::connect(action, &QAction::triggered, context, [selected, choice] {
            selected(choice);
        });
    }
}

template<typename Device>
auto findById(QList<Device> &devices, const QString &id)
{
    return std::ranges::find(devices, id, &Device::id);
}

/// Without a chosen row every button is disabled, and it looks as if nothing can be done.
void selectSomething(QTreeWidget *list)
{
    if (list->currentItem() == nullptr && list->topLevelItemCount() > 0) {
        list->setCurrentItem(list->topLevelItem(0));
    }
}

} // namespace

SettingsDialog::SettingsDialog(KnownVm vm, bool running, QSet<QString> takenMacs, QWidget *parent)
    : KPageDialog(parent)
    , m_vm(std::move(vm))
    , m_running(running)
    , m_takenMacs(std::move(takenMacs))
{
    const VmConfig config = m_vm.validConfig();
    setWindowTitle(i18nc("@title:window", "Settings of %1", config.name));
    setFaceType(KPageDialog::List);
    setStandardButtons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);

    auto *header = new QWidget(this);
    auto *headerLayout = new QVBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    m_message = new KMessageWidget(header);
    m_message->setObjectName("message"_L1);
    m_message->setWordWrap(true);
    m_message->hide();
    headerLayout->addWidget(m_message);
    if (m_running) {
        auto *note =
            new KMessageWidget(i18n("The virtual machine is running. Disks with VirtIO or NVMe, network cards, and what is marked as changeable are changed at "
                                    "once. The rest takes effect at its next start. The machine type and the firmware can only be changed when it is stopped."),
                               header);
        note->setObjectName("running"_L1);
        note->setCloseButtonVisible(false);
        note->setWordWrap(true);
        headerLayout->addWidget(note);
    }
    m_hardwareWarning = new KMessageWidget(header);
    m_hardwareWarning->setObjectName("hardwarewarning"_L1);
    m_hardwareWarning->setMessageType(KMessageWidget::Warning);
    m_hardwareWarning->setCloseButtonVisible(false);
    m_hardwareWarning->setWordWrap(true);
    m_hardwareWarning->hide();
    headerLayout->addWidget(m_hardwareWarning);

    buildGeneralPage();
    buildResourcesPage();
    buildMachinePage();
    buildStoragePage();
    buildBootPage();
    buildNetworkPage();
    buildScreenPage();
    buildSerialPage();
    buildUsbPage();
    buildCardsPage();
    buildFoldersPage();
    buildStartPage();
    buildLinksPage();
    buildAdvancedPage();
    if (config.isTemplate) {
        // To look at. The pages themselves stay reachable (TPL-1).
        auto *note = new KMessageWidget(i18n("This is a template, whose settings do not change. Turn it back into a virtual machine to change them."), header);
        note->setObjectName("template"_L1);
        note->setCloseButtonVisible(false);
        note->setWordWrap(true);
        headerLayout->addWidget(note);
        setStandardButtons(QDialogButtonBox::Close);
        const auto *pages = qobject_cast<KPageWidgetModel *>(pageWidget()->model());
        for (int row = 0; pages != nullptr && row < pages->rowCount(); ++row) {
            pages->item(pages->index(row, 0))->widget()->setEnabled(false);
        }
    }
    pageWidget()->setPageHeader(header);
    if (auto *list = pageWidget()->findChild<QAbstractItemView *>(QString(), Qt::FindDirectChildrenOnly)) {
        list->setAccessibleName(i18nc("@label", "Pages"));
    }
    if (const auto *search = pageWidget()->findChild<QWidget *>(u"KPageView::Search"_s)) {
        const QList<QLineEdit *> fields = search->findChildren<QLineEdit *>();
        for (QLineEdit *field : fields) {
            field->setAccessibleName(i18nc("@label:textbox", "Search in the settings"));
        }
    }
    load(config);

    runInBackground(this, &OsList::all, [this](const QList<OsEntry> &entries) {
        m_system->setEntries(entries);
    });
    runInBackground(
        this,
        [] {
            return QemuProbe::cached(Paths::qemuBinary());
        },
        [this](const Result<QemuInfo> &qemu) {
            if (!qemu) {
                return;
            }
            m_qemu = *qemu;
            m_advanced->setQemu(*qemu);
            m_config = this->config();
            showMachine();
        });
    resize(860, 600);
}

SettingsDialog::~SettingsDialog()
{
    discardNewImages();
}

void SettingsDialog::buildGeneralPage()
{
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);
    FormGroups::add(form, u"computer"_s, i18nc("@title:group", "System"));
    m_system = new OsSelector(page);
    m_system->setObjectName("system"_L1);
    m_system->setToolTip(i18nc("@info:tooltip", "Which system is installed. It only says what this application suggests; the hardware stays as it is."));
    form->addRow(i18nc("@label:listbox", "System:"), m_system);
    FormGroups::add(form, u"document-edit"_s, i18nc("@title:group", "Notes"));
    m_description = new QPlainTextEdit(page);
    m_description->setObjectName("description"_L1);
    m_description->setTabChangesFocus(true);
    form->addRow(i18nc("@label:textbox", "Description:"), m_description);
    KPageWidgetItem *item = addPage(page, i18nc("@title:tab", "General"));
    item->setIcon(QIcon::fromTheme(u"computer"_s));
}

void SettingsDialog::buildResourcesPage()
{
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);
    FormGroups::add(form, u"cpu"_s, i18nc("@title:group", "Processors"));
    m_processors = new ProcessorFields(form, ProcessorFields::Detail::Everything, this);
    m_cpuModel = new DropDown(page);
    m_cpuModel->setObjectName("cpumodel"_L1);
    m_cpuModel->setToolTip(Hardware::cpuModelHint());
    form->addRow(i18nc("@label:listbox", "Processor model:"), m_cpuModel);
    m_hyperv = new QCheckBox(i18nc("@option:check", "Functions of Hyper-V, for Microsoft Windows Vista and later"), page);
    m_hyperv->setObjectName("hyperv"_L1);
    m_hyperv->setToolTip(Hints::hyperV());
    connect(m_hyperv, &QCheckBox::toggled, this, [this](bool on) {
        if (m_advanced != nullptr) {
            m_advanced->setHyperv(on);
        }
    });
    form->addRow(QString(), m_hyperv);
    FormGroups::add(form, u"memory"_s, i18nc("@title:group", "Memory"));
    m_memory = new SizeEdit({SizeEdit::Unit::MiB, SizeEdit::Unit::GiB}, Limits::MinMemoryMiB * BytesPerMiB, Limits::MaxMemoryMiB * BytesPerMiB, page);
    m_memory->setName(i18nc("@label:spinbox", "Memory"));
    m_memory->setObjectName("memory"_L1);
    m_memory->setToolTip(i18nc("@info:tooltip", "What the virtual machine can use at most. It takes it from this computer as it needs it."));
    form->addRow(i18nc("@label:spinbox", "Memory:"), m_memory);
    m_growing = new QCheckBox(i18nc("@option:check", "Add memory while the virtual machine runs"), page);
    m_growing->setObjectName("growing"_L1);
    m_growing->setToolTip(i18nc("@info:tooltip",
                                "Raise the memory above while the guest uses it, in steps of 128 MiB. Less memory always waits for the next start. For Linux "
                                "and 64-bit Microsoft Windows."));
    form->addRow(QString(), m_growing);
    m_maximum = new SizeEdit({SizeEdit::Unit::MiB, SizeEdit::Unit::GiB}, Limits::MinMemoryMiB * BytesPerMiB, Limits::MaxMemoryMiB * BytesPerMiB, page);
    m_maximum->setName(i18nc("@label:spinbox", "Maximum of memory"));
    m_maximum->setObjectName("maximum"_L1);
    m_maximum->setToolTip(i18nc("@info:tooltip", "Up to this much can be added while the guest runs. The maximum itself changes at the next start."));
    m_maximum->setEnabled(false);
    form->addRow(i18nc("@label:spinbox", "Up to:"), m_maximum);
    connect(m_growing, &QCheckBox::toggled, m_maximum, &QWidget::setEnabled);
    connect(m_growing, &QCheckBox::clicked, this, [this](bool on) {
        if (on && m_maximum->bytes() <= m_memory->bytes()) {
            m_maximum->setBytes(std::min(m_memory->bytes() * 2, Limits::MaxMemoryMiB * BytesPerMiB));
        }
    });
    m_balloon = new QCheckBox(i18nc("@option:check", "Give memory back that the guest does not use"), page);
    m_balloon->setObjectName("balloon"_L1);
    m_balloon->setToolTip(i18nc("@info:tooltip", "Memory ballooning. Linux has the driver for it, Microsoft Windows gets it from the VirtIO disc."));
    connect(m_balloon, &QCheckBox::clicked, this, [this](bool on) {
        if (const Status changed = Allocator::setBalloon(m_config, on); !changed) {
            showProblem(changed.error().fullText());
            m_balloon->setChecked(!on);
        }
    });
    form->addRow(QString(), m_balloon);
    KPageWidgetItem *item = addPage(page, i18nc("@title:tab", "Processors and Memory"));
    item->setIcon(QIcon::fromTheme(u"cpu"_s));
}

void SettingsDialog::buildMachinePage()
{
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);
    const auto addList = [&](const QString &objectName, const QString &label) {
        auto *list = new DropDown(page);
        list->setObjectName(objectName);
        form->addRow(label, list);
        return list;
    };
    FormGroups::add(form, u"computer"_s, i18nc("@title:group", "Main Board"));
    m_chipset = addList(u"chipset"_s, i18nc("@label:listbox", "Machine type:"));
    m_chipset->setToolTip(Hints::chipset());
    connect(m_chipset, &QComboBox::currentIndexChanged, this, &SettingsDialog::changeChipset);
    m_machine = addList(u"machine"_s, i18nc("@label:listbox", "Machine version:"));
    m_machine->setToolTip(
        i18nc("@info:tooltip", "The hardware as this version of QEMU made it. It stays the same when QEMU is updated, so that the guest notices nothing."));
    connect(m_machine, &QComboBox::currentTextChanged, this, &SettingsDialog::updateHardwareWarning);
    m_clock = addList(u"clock"_s, i18nc("@label:listbox", "Clock:"));
    m_clock->setToolTip(i18nc("@info:tooltip", "What the clock of the computer says. With the wrong choice the time in the guest is some hours off."));
    m_clock->addItem(i18nc("@item:inlistbox clock", "UTC, for Linux and BSD"), static_cast<int>(ClockBase::Utc));
    m_clock->addItem(i18nc("@item:inlistbox clock", "Local time, for Microsoft Windows and DOS"), static_cast<int>(ClockBase::LocalTime));
    FormGroups::add(form, u"preferences-security"_s, i18nc("@title:group", "Start and Security"));
    m_firmware = addList(u"firmware"_s, i18nc("@label:listbox", "Firmware:"));
    m_firmware->setToolTip(Hints::firmware());
    connect(m_firmware, &QComboBox::currentIndexChanged, this, [this] {
        m_config = config();
        showMachine();
        updateHardwareWarning();
    });
    m_secureBoot = new QCheckBox(i18nc("@option:check", "Secure Boot"), page);
    m_secureBoot->setObjectName("secureboot"_L1);
    m_secureBoot->setToolTip(Hints::secureBoot());
    connect(m_secureBoot, &QCheckBox::toggled, this, &SettingsDialog::updateHardwareWarning);
    form->addRow(QString(), m_secureBoot);
    m_tpm = new QCheckBox(i18nc("@option:check", "TPM 2.0"), page);
    m_tpm->setObjectName("tpm"_L1);
    m_tpm->setToolTip(Hints::tpm());
    connect(m_tpm, &QCheckBox::toggled, this, &SettingsDialog::updateHardwareWarning);
    form->addRow(QString(), m_tpm);
    m_reset = new QPushButton(QIcon::fromTheme(u"edit-reset"_s), i18nc("@action:button", "Reset UEFI Settings…"), page);
    m_reset->setObjectName("resetuefi"_L1);
    m_reset->setToolTip(i18nc("@info:tooltip", "For a system that no longer starts because of its boot entries or keys"));
    connect(m_reset, &QPushButton::clicked, this, &SettingsDialog::askResetUefi);
    form->addRow(QString(), m_reset);
    FormGroups::add(form, u"preferences-other"_s, i18nc("@title:group", "Other Devices"));
    m_rng = new QCheckBox(i18nc("@option:check", "Random number device"), page);
    m_rng->setObjectName("rng"_L1);
    m_rng->setToolTip(i18nc("@info:tooltip",
                            "Gives the guest good random numbers for its keys, soon after its start. Linux has the driver for it, Microsoft Windows gets it "
                            "from the VirtIO disc."));
    connect(m_rng, &QCheckBox::clicked, this, [this](bool on) {
        if (const Status changed = Allocator::setRng(m_config, on); !changed) {
            showProblem(changed.error().fullText());
            m_rng->setChecked(!on);
        }
    });
    form->addRow(QString(), m_rng);
    KPageWidgetItem *item = addPage(page, i18nc("@title:tab", "Machine"));
    item->setIcon(QIcon::fromTheme(u"preferences-devices-tree"_s));
}

void SettingsDialog::buildStoragePage()
{
    auto *page = new QWidget;
    m_drives = new QTreeWidget(page);
    m_drives->setObjectName("drives"_L1);
    m_drives->setAccessibleName(i18nc("@title", "Drives"));
    m_drives->setRootIsDecorated(false);
    m_drives->setHeaderLabels({i18nc("@title:column", "Drive"), i18nc("@title:column", "Connection"), i18nc("@title:column", "File")});
    QVBoxLayout *buttons = listWithButtons(page, m_drives, {});
    m_addDrive = addButton(buttons, u"list-add"_s, i18nc("@action:button", "Add"), u"adddrive"_s);
    auto *menu = new QMenu(m_addDrive);
    menu->addAction(QIcon::fromTheme(u"drive-harddisk"_s), i18nc("@action:inmenu", "New Disk…"), this, &SettingsDialog::askNewDisk);
    menu->addAction(QIcon::fromTheme(u"edit-copy"_s), i18nc("@action:inmenu", "Copy of a Disk Image…"), this, &SettingsDialog::askImport);
    menu->addAction(QIcon::fromTheme(u"document-open"_s), i18nc("@action:inmenu", "Existing Disk Image…"), this, &SettingsDialog::askInPlace);
    menu->addAction(QIcon::fromTheme(u"drive-harddisk-usb"_s, QIcon::fromTheme(u"drive-harddisk"_s)),
                    i18nc("@action:inmenu", "Physical Disk…"),
                    this,
                    &SettingsDialog::askPhysical)
        ->setObjectName("addphysical"_L1);
    menu->addAction(QIcon::fromTheme(u"media-optical"_s), i18nc("@action:inmenu", "CD Drive"), this, &SettingsDialog::addCdrom)->setObjectName("addcdrom"_L1);
    m_addFloppy = menu->addAction(QIcon::fromTheme(u"media-floppy"_s), i18nc("@action:inmenu", "Floppy Drive"), this, &SettingsDialog::addFloppy);
    m_addFloppy->setObjectName("addfloppy"_L1);
    m_addDrive->setMenu(menu);
    m_connection = addButton(buttons, u"drive-harddisk"_s, i18nc("@action:button", "Connection"), u"connection"_s);
    m_connection->setMenu(new QMenu(m_connection));
    m_connection->setToolTip(Hints::diskConnection());
    m_grow = addButton(buttons, u"zoom-in"_s, i18nc("@action:button makes a disk larger", "Grow…"), u"grow"_s);
    m_grow->setToolTip(i18nc("@info:tooltip", "Makes the disk larger. Its content stays."));
    connect(m_grow, &QPushButton::clicked, this, &SettingsDialog::askGrow);
    m_changePassword = addButton(buttons, u"dialog-password"_s, i18nc("@action:button", "Password…"), u"diskpasswordchange"_s);
    m_changePassword->setToolTip(i18nc("@info:tooltip", "Another password for all encrypted disks of this virtual machine"));
    connect(m_changePassword, &QPushButton::clicked, this, &SettingsDialog::askNewPassword);
    m_insert = addButton(buttons, u"media-optical"_s, i18nc("@action:button", "Insert…"), u"insert"_s);
    m_eject = addButton(buttons, u"media-eject"_s, i18nc("@action:button", "Eject"), u"eject"_s);
    m_removeDrive = addButton(buttons, u"list-remove"_s, i18nc("@action:button", "Remove"), u"removedrive"_s);
    m_removeDrive->setToolTip(i18nc("@info:tooltip", "Removes the drive from the virtual machine. Its file is kept."));
    m_writeProtected = new QCheckBox(i18nc("@option:check", "Write-protected"), page);
    m_writeProtected->setObjectName("writeprotected"_L1);
    m_writeProtected->setToolTip(i18nc("@info:tooltip", "The guest can read the drive and not change it"));
    buttons->addWidget(m_writeProtected);
    buttons->addStretch();
    m_diskOptions = new DiskOptionsEdit(page);
    page->layout()->addWidget(m_diskOptions);
    connect(m_diskOptions, &DiskOptionsEdit::changed, this, [this] {
        const QTreeWidgetItem *current = m_drives->currentItem();
        if (const auto disk = findById(m_config.disks, current != nullptr ? current->data(0, IdRole).toString() : QString()); disk != m_config.disks.end()) {
            m_diskOptions->apply(*disk);
        }
    });
    connect(m_drives, &QTreeWidget::itemSelectionChanged, this, &SettingsDialog::updateButtons);
    connect(m_removeDrive, &QPushButton::clicked, this, &SettingsDialog::removeDrive);
    connect(m_insert, &QPushButton::clicked, this, &SettingsDialog::askMedium);
    connect(m_eject, &QPushButton::clicked, this, [this] {
        changeMedium({});
    });
    connect(m_writeProtected, &QCheckBox::clicked, this, [this](bool on) {
        const QTreeWidgetItem *current = m_drives->currentItem();
        const QString id = current != nullptr ? current->data(0, IdRole).toString() : QString();
        if (const auto disk = findById(m_config.disks, id); disk != m_config.disks.end()) {
            if (disk->physical && !on) {
                askWritable(*disk);
                return;
            }
            disk->readOnly = on;
        } else if (const auto floppy = findById(m_config.floppies, id); floppy != m_config.floppies.end()) {
            floppy->readOnly = on;
        }
        showDrives();
    });
    KPageWidgetItem *item = addPage(page, i18nc("@title:tab", "Drives"));
    item->setIcon(QIcon::fromTheme(u"drive-harddisk"_s));
    m_drivesPage = item;
}

void SettingsDialog::buildBootPage()
{
    auto *page = new QWidget;
    m_boot = new QListWidget(page);
    m_boot->setObjectName("boot"_L1);
    m_boot->setAccessibleName(i18nc("@title", "Boot order"));
    QVBoxLayout *buttons = listWithButtons(page, m_boot, i18n("The virtual machine tries the marked drives from top to bottom. It skips an empty one."));
    m_bootUp = addButton(buttons, u"go-up"_s, i18nc("@action:button", "Move Up"), u"bootup"_s);
    m_bootDown = addButton(buttons, u"go-down"_s, i18nc("@action:button", "Move Down"), u"bootdown"_s);
    buttons->addStretch();
    connect(m_bootUp, &QPushButton::clicked, this, [this] {
        moveBoot(-1);
    });
    connect(m_bootDown, &QPushButton::clicked, this, [this] {
        moveBoot(1);
    });
    connect(m_boot, &QListWidget::currentRowChanged, this, &SettingsDialog::updateButtons);
    connect(m_boot, &QListWidget::itemChanged, this, &SettingsDialog::readBootOrder);
    KPageWidgetItem *item = addPage(page, i18nc("@title:tab", "Boot Order"));
    item->setIcon(QIcon::fromTheme(u"system-reboot"_s));
}

void SettingsDialog::buildNetworkPage()
{
    auto *page = new QWidget;
    m_network = new QTreeWidget(page);
    m_network->setObjectName("network"_L1);
    m_network->setAccessibleName(i18nc("@title", "Network cards"));
    m_network->setHeaderLabels({i18nc("@title:column", "Network Card"), i18nc("@title:column", "Model"), i18nc("@title:column", "Connection")});
    QVBoxLayout *buttons =
        listWithButtons(page,
                        m_network,
                        i18n("The guest finds the cards in this order. A port forward makes a port of the virtual machine reachable through this computer."));
    QPushButton *addNic = addButton(buttons, u"list-add"_s, i18nc("@action:button", "Add Card"), u"addnic"_s);
    m_nicModel = addButton(buttons, u"network-card"_s, i18nc("@action:button", "Model"), u"nicmodel"_s);
    m_nicModel->setMenu(new QMenu(m_nicModel));
    m_nicModel->setToolTip(Hints::nicModel());
    m_nicUp = addButton(buttons, u"go-up"_s, i18nc("@action:button", "Move Up"), u"nicup"_s);
    m_nicDown = addButton(buttons, u"go-down"_s, i18nc("@action:button", "Move Down"), u"nicdown"_s);
    m_addForward = addButton(buttons, u"list-add"_s, i18nc("@action:button", "Add Port Forward…"), u"addforward"_s);
    m_addForward->setToolTip(i18nc("@info:tooltip", "Only for a card that is connected through this computer (NAT)"));
    m_removeNetwork = addButton(buttons, u"list-remove"_s, i18nc("@action:button", "Remove"), u"removenetwork"_s);
    buttons->addStretch();
    connect(m_network, &QTreeWidget::itemSelectionChanged, this, &SettingsDialog::updateButtons);
    connect(addNic, &QPushButton::clicked, this, [this] {
        const Result<QString> added = VmManager::addNic(m_config, VmManager::NicLink{}, Profiles::nicModelFor(m_config), m_takenMacs);
        if (!added) {
            showProblem(added.error().fullText());
            return;
        }
        m_takenMacs.insert(findById(m_config.nics, *added)->mac);
        showNetwork();
    });
    // What the selected card is connected to.
    m_nicBox = new QGroupBox(page);
    m_nicBox->setObjectName("nicbox"_L1);
    auto *form = new QFormLayout(m_nicBox);
    m_nicLink = new NetworkLinkEdit(m_nicBox);
    m_nicLink->setObjectName("niclink"_L1);
    form->addRow(i18nc("@label:listbox", "Connected to:"), m_nicLink);
    m_cable = new QCheckBox(i18nc("@option:check", "The cable is plugged in"), m_nicBox);
    m_cable->setObjectName("cable"_L1);
    m_cable->setToolTip(i18nc("@info:tooltip", "Without it the guest sees a card that is not connected"));
    form->addRow(QString(), m_cable);
    auto *address = new QWidget(m_nicBox);
    auto *addressLayout = new QHBoxLayout(address);
    addressLayout->setContentsMargins(0, 0, 0, 0);
    m_mac = new QLineEdit(address);
    m_mac->setObjectName("mac"_L1);
    m_mac->setAccessibleName(i18nc("@label:textbox", "MAC address"));
    m_mac->setToolTip(i18nc("@info:tooltip", "The address of the card in the network. After a change the guest may see a new card."));
    addressLayout->addWidget(m_mac, 1);
    auto *newAddress = new QPushButton(QIcon::fromTheme(u"view-refresh"_s), i18nc("@action:button makes a new MAC address", "New"), address);
    newAddress->setObjectName("newmac"_L1);
    addressLayout->addWidget(newAddress);
    form->addRow(i18nc("@label:textbox", "MAC address:"), address);
    m_mtu = new QSpinBox(m_nicBox);
    m_mtu->setObjectName("mtu"_L1);
    // The value below the smallest one stands for "none".
    m_mtu->setRange(Limits::MinMtu - 1, Limits::MaxMtu);
    m_mtu->setSpecialValueText(i18nc("@item:valuesuffix size of a packet", "Automatic"));
    SizeEdit::alignNumber(m_mtu);
    m_mtu->setToolTip(
        i18nc("@info:tooltip",
              "The largest packet of the card. A VirtIO card tells the guest, and so does NAT. On a bridge, the bridge and its interface need the same size."));
    form->addRow(i18nc("@label:spinbox", "MTU:"), m_mtu);
    m_vhost = new QCheckBox(i18nc("@option:check", "Let the kernel move the traffic (vhost-net)"), m_nicBox);
    m_vhost->setObjectName("vhost"_L1);
    m_vhost->setToolTip(i18nc("@info:tooltip", "Faster, but the traffic of the card cannot be captured then. Counts from the next start."));
    form->addRow(QString(), m_vhost);
    page->layout()->addWidget(m_nicBox);
    const auto change = [this](const auto &apply) {
        const QTreeWidgetItem *current = m_network->currentItem();
        const auto nic = findById(m_config.nics, current != nullptr ? current->data(0, IdRole).toString() : QString());
        if (nic != m_config.nics.end()) {
            apply(*nic);
            showNetwork();
        }
    };
    connect(m_nicLink, &NetworkLinkEdit::changed, this, [this, change] {
        change([this](NicConfig &nic) {
            VmManager::setLink(nic, m_nicLink->link());
        });
    });
    connect(m_cable, &QCheckBox::clicked, this, [change](bool pluggedIn) {
        change([pluggedIn](NicConfig &nic) {
            nic.cable = pluggedIn;
        });
    });
    connect(m_vhost, &QCheckBox::clicked, this, [change](bool on) {
        change([on](NicConfig &nic) {
            nic.vhost = on;
        });
    });
    connect(m_mac, &QLineEdit::textEdited, this, [this](const QString &text) {
        // The list is not made again: that would move the cursor.
        const QTreeWidgetItem *current = m_network->currentItem();
        if (const auto nic = findById(m_config.nics, current != nullptr ? current->data(0, IdRole).toString() : QString()); nic != m_config.nics.end()) {
            nic->mac = text.trimmed().toLower();
        }
    });
    connect(newAddress, &QPushButton::clicked, this, [this, change] {
        change([this](NicConfig &nic) {
            nic.mac = Allocator::generateMac(m_takenMacs);
            m_takenMacs.insert(nic.mac);
        });
    });
    connect(m_mtu, &QSpinBox::valueChanged, this, [this] {
        const QTreeWidgetItem *current = m_network->currentItem();
        if (const auto nic = findById(m_config.nics, current != nullptr ? current->data(0, IdRole).toString() : QString()); nic != m_config.nics.end()) {
            nic->mtu = m_mtu->value() < Limits::MinMtu ? 0 : m_mtu->value();
        }
    });
    connect(m_nicUp, &QPushButton::clicked, this, [this] {
        moveNic(-1);
    });
    connect(m_nicDown, &QPushButton::clicked, this, [this] {
        moveNic(1);
    });
    connect(m_addForward, &QPushButton::clicked, this, &SettingsDialog::addForward);
    connect(m_removeNetwork, &QPushButton::clicked, this, &SettingsDialog::removeNetworkItem);
    KPageWidgetItem *item = addPage(page, i18nc("@title:tab", "Network"));
    item->setIcon(QIcon::fromTheme(u"network-wired"_s));
}

void SettingsDialog::buildScreenPage()
{
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);
    FormGroups::add(form, u"video-display"_s, i18nc("@title:group", "Screen"));
    m_video = new DropDown(page);
    m_video->setObjectName("video"_L1);
    m_video->setToolTip(Hints::displayAdapter());
    connect(m_video, &QComboBox::currentIndexChanged, this, &SettingsDialog::updateHardwareWarning);
    form->addRow(i18nc("@label:listbox", "Display adapter:"), m_video);
    m_screens = new QSpinBox(page);
    m_screens->setObjectName("screens"_L1);
    m_screens->setRange(1, Limits::MaxScreens);
    SizeEdit::alignNumber(m_screens);
    m_screens->setToolTip(i18nc(
        "@info:tooltip",
        "More than one needs the VirtIO display adapter and a driver for it in the guest. Linux has that driver, Microsoft Windows does not at this time. "
        "The other screens are opened from the Screen menu. Keep them next to each other in the guest, from left to right."));
    form->addRow(i18nc("@label:spinbox", "Screens:"), m_screens);
    m_acceleration = new QCheckBox(i18nc("@option:check", "3D acceleration (OpenGL, experimental)"), page);
    m_acceleration->setObjectName("acceleration"_L1);
    m_acceleration->setToolTip(Hints::acceleration());
    form->addRow(QString(), m_acceleration);
    m_renderer = new DropDown(page);
    m_renderer->setObjectName("renderer"_L1);
    m_renderer->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_renderer->setMinimumContentsLength(24);
    m_renderer->setToolTip(i18nc("@info:tooltip", "The graphics card of this computer that draws for the guest."));
    form->addRow(i18nc("@label:listbox", "Drawn by:"), m_renderer);
    connect(m_acceleration, &QCheckBox::toggled, m_renderer, &QWidget::setEnabled);
    connect(m_acceleration, &QCheckBox::toggled, this, &SettingsDialog::updateHardwareWarning);
    const auto limitScreens = [this] {
        const bool several = chosen<VideoModel>(m_video) == VideoModel::Virtio;
        m_screens->setEnabled(several);
        m_acceleration->setEnabled(several);
        if (!several) {
            m_screens->setValue(1);
            m_acceleration->setChecked(false);
        }
    };
    connect(m_video, &QComboBox::currentIndexChanged, this, limitScreens);
    FormGroups::add(form, u"audio-card"_s, i18nc("@title:group", "Sound"));
    m_sound = new DropDown(page);
    m_sound->setObjectName("sound"_L1);
    m_sound->setToolTip(Hints::soundCard());
    connect(m_sound, &QComboBox::currentIndexChanged, this, [this] {
        // The card may need a place among the other ones.
        if (const Status changed = Allocator::setSoundModel(m_config, chosen<SoundModel>(m_sound)); !changed) {
            showProblem(changed.error().fullText());
        }
        m_config.sound.output = m_soundOutput->isChecked() ? SoundOutput::PipeWire : SoundOutput::Off;
        showMachine();
    });
    form->addRow(i18nc("@label:listbox", "Sound card:"), m_sound);
    m_soundOutput = new QCheckBox(i18nc("@option:check", "Play its sound on this computer"), page);
    m_soundOutput->setObjectName("soundoutput"_L1);
    form->addRow(QString(), m_soundOutput);
    m_microphone = new QCheckBox(i18nc("@option:check", "Let it use the microphone"), page);
    m_microphone->setObjectName("microphone"_L1);
    m_microphone->setToolTip(Hints::microphone());
    connect(m_soundOutput, &QCheckBox::toggled, this, [this](bool on) {
        m_config.sound.output = on ? SoundOutput::PipeWire : SoundOutput::Off;
        m_microphone->setEnabled(on);
        if (!on) {
            m_microphone->setChecked(false);
        }
        updateHardwareWarning();
    });
    connect(m_microphone, &QCheckBox::toggled, this, &SettingsDialog::updateHardwareWarning);
    form->addRow(QString(), m_microphone);
    FormGroups::add(form, u"preferences-desktop-user"_s, i18nc("@title:group", "Work Together With the Guest"));
    m_spiceAgent = new QCheckBox(i18nc("@option:check", "Channel for the desktop agent"), page);
    m_spiceAgent->setObjectName("spiceagent"_L1);
    m_spiceAgent->setToolTip(Hints::spiceAgent());
    m_qemuAgent = new QCheckBox(i18nc("@option:check", "Channel for the QEMU guest agent"), page);
    m_qemuAgent->setObjectName("qemuagent"_L1);
    m_qemuAgent->setToolTip(Hints::qemuAgent());
    for (QCheckBox *agent : {m_spiceAgent, m_qemuAgent}) {
        connect(agent, &QCheckBox::toggled, this, [this] {
            // The card with the channels needs a place among the other ones.
            if (const Status changed = Allocator::setGuestAgents(m_config, m_spiceAgent->isChecked(), m_qemuAgent->isChecked()); !changed) {
                showProblem(changed.error().fullText());
                showMachine();
            }
        });
        form->addRow(QString(), agent);
    }
    FormGroups::add(form, u"input-mouse"_s, i18nc("@title:group", "Mouse and USB"));
    m_tablet = new QCheckBox(i18nc("@option:check", "Tablet in place of a mouse"), page);
    m_tablet->setObjectName("tablet"_L1);
    m_tablet->setToolTip(
        i18nc("@info:tooltip", "The pointer then moves freely between the guest and the desktop. Every system since Microsoft Windows 2000 knows one."));
    form->addRow(QString(), m_tablet);
    m_usb = new DropDown(page);
    m_usb->setObjectName("usb"_L1);
    m_usb->setToolTip(i18nc("@info:tooltip", "USB 3 suits every system since Microsoft Windows 8. Older ones have no driver for it and need USB 2 or USB 1."));
    form->addRow(i18nc("@label:listbox", "USB controller:"), m_usb);
    KPageWidgetItem *item = addPage(page, i18nc("@title:tab", "Screen, Sound and Input"));
    item->setIcon(QIcon::fromTheme(u"video-display"_s));
}

void SettingsDialog::buildSerialPage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins({});
    m_serials = new SerialPortsEdit;
    layout->addWidget(m_serials, 1);
    auto *form = new QFormLayout;
    form->setContentsMargins(m_serials->layout()->contentsMargins());
    layout->addLayout(form);
    FormGroups::add(form, u"document-print"_s, i18nc("@title:group", "Parallel Port"));
    m_parallelPort = new QCheckBox(i18nc("@option:check", "Printer port that writes to a file"), page);
    m_parallelPort->setObjectName("parallelport"_L1);
    m_parallelPort->setToolTip(i18nc("@info:tooltip",
                                     "LPT1 for printing from old systems. What the guest sends to the printer is added to the file parallel.prn in the folder "
                                     "of the virtual machine: text for a printer without a driver, or the language of the printer that the guest has a "
                                     "driver for, such as PostScript."));
    form->addRow(QString(), m_parallelPort);
    auto *show = new QPushButton(QIcon::fromTheme(u"document-open-folder"_s), i18nc("@action:button", "Show What Was Printed"), page);
    show->setObjectName("showprinted"_L1);
    const QString printed = CommandLine::printFile(m_vm.folder);
    show->setVisible(QFileInfo::exists(printed));
    connect(show, &QPushButton::clicked, this, [printed] {
        KIO::highlightInFileManager({QUrl::fromLocalFile(printed)});
    });
    auto *row = new QHBoxLayout;
    row->addWidget(show);
    row->addStretch();
    form->addRow(QString(), row);
    KPageWidgetItem *item = addPage(page, i18nc("@title:tab", "Ports"));
    item->setIcon(QIcon::fromTheme(u"utilities-terminal"_s));
}

void SettingsDialog::buildUsbPage()
{
    m_usbDevices = new UsbDevicesEdit;
    KPageWidgetItem *item = addPage(m_usbDevices, i18nc("@title:tab", "USB Devices"));
    item->setIcon(QIcon::fromTheme(u"drive-removable-media-usb"_s));
}

void SettingsDialog::buildCardsPage()
{
    m_cards = new CardsEdit;
    KPageWidgetItem *item = addPage(m_cards, i18nc("@title:tab", "Cards"));
    item->setIcon(QIcon::fromTheme(u"audio-card"_s));
}

/// The graphics cards that can draw for the guest (GL-3).
void SettingsDialog::fillRenderers(const QString &chosen)
{
    m_renderer->clear();
    m_renderer->addItem(i18nc("@item:inlistbox graphics card for 3D", "The card of the screen"), QString());
    const QList<HostCards::Renderer> renderers = HostCards::renderers(HostUse::thisComputer());
    for (const HostCards::Renderer &renderer : renderers) {
        m_renderer->addItem(i18nc("the name of a card and its place", "%1 (%2)", renderer.name, HostCards::shortAddress(renderer.address)), renderer.address);
    }
    if (!chosen.isEmpty() && m_renderer->findData(chosen) < 0) {
        m_renderer->addItem(i18nc("@item:inlistbox", "%1 (not there)", HostCards::shortAddress(chosen)), chosen);
    }
    m_renderer->setCurrentIndex(m_renderer->findData(chosen));
    // The names are longer than the field.
    for (int i = 0; i < m_renderer->count(); ++i) {
        m_renderer->setItemData(i, m_renderer->itemText(i), Qt::ToolTipRole);
    }
}

void SettingsDialog::buildFoldersPage()
{
    m_folders = new SharedFoldersEdit;
    connect(m_folders, &SharedFoldersEdit::addRequested, this, &SettingsDialog::addFolder);
    connect(m_folders, &SharedFoldersEdit::removeRequested, this, [this](const QString &id) {
        m_config.sharedFolders.removeIf([&id](const SharedFolderConfig &folder) {
            return folder.id == id;
        });
        m_folders->setFolders(m_config.sharedFolders);
    });
    connect(m_folders, &SharedFoldersEdit::changed, this, [this] {
        m_config.sharedFolders = m_folders->folders();
    });
    KPageWidgetItem *item = addPage(m_folders, i18nc("@title:tab", "Shared Folders"));
    item->setIcon(QIcon::fromTheme(u"folder-publicshare"_s, QIcon::fromTheme(u"folder"_s)));
    m_foldersPage = item;
}

void SettingsDialog::addFolder(const QString &path)
{
    SharedFolderConfig folder;
    folder.path = path;
    folder.name = SharedFolders::suggestedName(path, m_config.sharedFolders);
    if (const Status added = Allocator::addSharedFolder(m_config, folder); !added) {
        showProblem(added.error().fullText());
        return;
    }
    m_folders->setFolders(m_config.sharedFolders);
}

void SettingsDialog::buildStartPage()
{
    auto *page = new QWidget;
    auto *form = new QFormLayout(page);
    FormGroups::add(form, u"system-run"_s, i18nc("@title:group", "Start and Stop"));
    m_autostart = new QCheckBox(i18nc("@option:check", "Start this virtual machine at login"), page);
    m_autostart->setObjectName("autostart"_L1);
    form->addRow(QString(), m_autostart);
    m_startOrder = new QSpinBox(page);
    m_startOrder->setObjectName("startorder"_L1);
    m_startOrder->setRange(0, Limits::MaxStartOrder);
    m_startOrder->setSpecialValueText(i18nc("@item:valuesuffix place in a row", "Last"));
    SizeEdit::alignNumber(m_startOrder);
    m_startOrder->setToolTip(i18nc("@info:tooltip", "Virtual machines that start at login do so from the lowest number to the highest"));
    form->addRow(i18nc("@label:spinbox", "Start order:"), m_startOrder);
    m_startDelay = new QSpinBox(page);
    m_startDelay->setObjectName("startdelay"_L1);
    m_startDelay->setRange(0, Limits::MaxStartDelaySec);
    m_startDelay->setSuffix(i18nc("unit after a number", " s"));
    SizeEdit::alignNumber(m_startDelay);
    m_startDelay->setToolTip(i18nc("@info:tooltip", "How long the next virtual machine waits after this one has started"));
    form->addRow(i18nc("@label:spinbox", "Delay for the next one:"), m_startDelay);
    for (QSpinBox *field : {m_startOrder, m_startDelay}) {
        field->setEnabled(false);
        connect(m_autostart, &QCheckBox::toggled, field, &QSpinBox::setEnabled);
    }
    m_shutdownTimeout = new QSpinBox(page);
    m_shutdownTimeout->setObjectName("shutdowntimeout"_L1);
    m_shutdownTimeout->setRange(1, Limits::MaxShutdownTimeoutSec);
    m_shutdownTimeout->setSuffix(i18nc("unit after a number", " s"));
    SizeEdit::alignNumber(m_shutdownTimeout);
    m_shutdownTimeout->setToolTip(i18nc("@info:tooltip", "How long the guest gets to shut down before it is powered off"));
    form->addRow(i18nc("@label:spinbox", "Time to shut down:"), m_shutdownTimeout);
    m_pauseAtSleep = new QCheckBox(i18nc("@option:check", "Pause it while this computer sleeps"), page);
    m_pauseAtSleep->setObjectName("pauseatsleep"_L1);
    form->addRow(QString(), m_pauseAtSleep);
    FormGroups::add(form, u"camera-photo"_s, i18nc("@title:group", "Automatic Snapshots"));
    m_autoSnapshots = new DropDown(page);
    m_autoSnapshots->setObjectName("autosnapshots"_L1);
    for (const auto &[schedule, text] : {std::pair{SnapshotSchedule::Off, i18nc("@item:inlistbox when a snapshot is made", "Never")},
                                         {SnapshotSchedule::Start, i18nc("@item:inlistbox when a snapshot is made", "Before each start")},
                                         {SnapshotSchedule::Hour, i18nc("@item:inlistbox when a snapshot is made", "Each hour")},
                                         {SnapshotSchedule::Day, i18nc("@item:inlistbox when a snapshot is made", "Each day")},
                                         {SnapshotSchedule::Week, i18nc("@item:inlistbox when a snapshot is made", "Each week")}}) {
        m_autoSnapshots->addItem(text, static_cast<int>(schedule));
    }
    form->addRow(i18nc("@label:listbox", "Make one:"), m_autoSnapshots);
    DropDown::alignWidths({m_autoSnapshots});
    m_keepSnapshots = new QSpinBox(page);
    m_keepSnapshots->setObjectName("keepsnapshots"_L1);
    m_keepSnapshots->setRange(1, Limits::MaxAutoSnapshots);
    SizeEdit::alignNumber(m_keepSnapshots);
    m_keepSnapshots->setToolTip(
        i18nc("@info:tooltip", "Older ones are deleted. A snapshot that you made or renamed always stays, and so does one that yours follow on."));
    form->addRow(i18nc("@label:spinbox", "Number to keep:"), m_keepSnapshots);
    connect(m_autoSnapshots, &QComboBox::currentIndexChanged, this, [this] {
        m_keepSnapshots->setEnabled(chosen<SnapshotSchedule>(m_autoSnapshots) != SnapshotSchedule::Off);
    });
    m_keepSnapshots->setEnabled(false);
    form->addRow(
        QString(),
        new WrappedLabel(
            i18n(
                "Snapshots are stored in the disk images themselves. They are no backup: when the drive breaks, they are lost too. None is made when less than "
                "10% of the drive is free."),
            page));
    FormGroups::add(form, u"object-locked"_s, i18nc("@title:group", "Protection"));
    m_protected = new QCheckBox(i18nc("@option:check", "Protect this virtual machine and its disks against deleting"), page);
    m_protected->setObjectName("protected"_L1);
    form->addRow(QString(), m_protected);
    KPageWidgetItem *item = addPage(page, i18nc("@title:tab", "Start and Protection"));
    item->setIcon(QIcon::fromTheme(u"system-run"_s));
}

void SettingsDialog::buildLinksPage()
{
    m_links = new LinksPage;
    KPageWidgetItem *item = addPage(m_links, i18nc("@title:tab", "Special Connections"));
    item->setIcon(QIcon::fromTheme(u"network-connect"_s));
}

void SettingsDialog::setTakenVsockNumbers(const QSet<qint64> &numbers)
{
    m_links->setTakenNumbers(numbers);
}

void SettingsDialog::buildAdvancedPage()
{
    m_advanced = new AdvancedPage;
    connect(m_advanced, &AdvancedPage::changed, this, &SettingsDialog::updateHardwareWarning);
    KPageWidgetItem *item = addPage(m_advanced, i18nc("@title:tab", "Advanced"));
    item->setIcon(QIcon::fromTheme(u"configure"_s));
}

void SettingsDialog::load(const VmConfig &config)
{
    m_original = config;
    m_config = config;
    m_system->setCurrentId(config.os);
    m_description->setPlainText(config.description);
    m_memory->setBytes(config.memory.sizeMiB * BytesPerMiB);
    m_growing->setChecked(config.memory.maximumMiB != 0);
    m_maximum->setBytes(std::max(config.memory.maximumMiB, config.memory.sizeMiB) * BytesPerMiB);
    m_processors->show(config.cpu);
    m_beforeChipset.reset();
    m_resetUefi = false;
    fillChoices(m_cpuModel, Hardware::cpuModels(config.machine.accel), config.cpu.model);
    m_hyperv->setChecked(config.cpu.hyperv);
    m_hyperv->setEnabled(config.machine.accel == Accel::Kvm || config.cpu.hyperv);
    m_clock->setCurrentIndex(m_clock->findData(static_cast<int>(config.machine.clock)));
    fillChoices(m_video, Hardware::videoModels(), config.video.model);
    m_screens->setValue(config.video.screens);
    m_screens->setEnabled(config.video.model == VideoModel::Virtio);
    m_acceleration->setChecked(config.video.acceleration);
    m_acceleration->setEnabled(config.video.model == VideoModel::Virtio);
    fillRenderers(config.video.renderCard);
    m_renderer->setEnabled(config.video.acceleration);
    fillChoices(m_usb, Hardware::usbControllers(), config.input.usbController);
    m_tablet->setChecked(config.input.tablet);
    m_serials->setSerials(config.serials);
    m_parallelPort->setChecked(config.parallelPort);
    m_usbDevices->setDevices(config.usbDevices);
    m_cards->show(config, [this] {
        const QString mac = Allocator::generateMac(m_takenMacs);
        m_takenMacs.insert(mac);
        return mac;
    });
    m_folders->setFolders(config.sharedFolders);
    m_balloon->setChecked(config.memory.balloon.has_value());
    m_rng->setChecked(config.rng.enabled);
    m_startOrder->setValue(config.lifecycle.startOrder);
    m_startDelay->setValue(config.lifecycle.startDelaySec);
    m_protected->setChecked(config.lifecycle.isProtected);
    m_pauseAtSleep->setChecked(config.lifecycle.pauseAtSleep);
    m_autoSnapshots->setCurrentIndex(m_autoSnapshots->findData(static_cast<int>(config.lifecycle.autoSnapshots.schedule)));
    m_keepSnapshots->setValue(config.lifecycle.autoSnapshots.keep);
    m_autostart->setChecked(config.lifecycle.autostart);
    m_shutdownTimeout->setValue(config.lifecycle.shutdownTimeoutSec);
    m_links->show(config);
    m_advanced->show(config);
    showMachine();
    showDrives();
    showBootOrder();
    showNetwork();
    updateHardwareWarning();
}

VmConfig SettingsDialog::config() const
{
    VmConfig config = m_config;
    config.os = m_system->currentId();
    config.description = m_description->toPlainText();
    config.memory.sizeMiB = m_memory->bytes() / BytesPerMiB;
    config.memory.maximumMiB = m_growing->isChecked() ? m_maximum->bytes() / BytesPerMiB : 0;
    m_processors->apply(config.cpu);
    config.cpu.model = chosen<CpuModel>(m_cpuModel);
    config.cpu.hyperv = m_hyperv->isChecked();
    config.machine.clock = chosen<ClockBase>(m_clock);
    const auto firmware = chosen<Firmware>(m_firmware);
    const bool secureBoot = firmware == Firmware::Uefi && m_secureBoot->isChecked();
    if (firmware == Firmware::Uefi && m_original.uefi && m_original.uefi->secureBoot == secureBoot) {
        // The present variable store fits.
        config.uefi = m_original.uefi;
    }
    VmManager::chooseFirmware(config, firmware, secureBoot);
    config.tpm.enabled = m_tpm->isChecked();
    config.video.model = chosen<VideoModel>(m_video);
    config.video.screens = m_screens->value();
    config.video.acceleration = m_acceleration->isChecked();
    config.video.renderCard = m_renderer->currentData().toString();
    config.sound.output = m_soundOutput->isChecked() ? SoundOutput::PipeWire : SoundOutput::Off;
    config.sound.microphone = m_microphone->isEnabled() && m_microphone->isChecked();
    if (const auto controller = chosen<UsbController>(m_usb); controller != config.input.usbController) {
        config.input.usbController = controller;
        config.input.usbPorts = InputConfig{}.usbPorts;
    }
    config.input.tablet = m_tablet->isChecked();
    config.usbDevices = m_usbDevices->devices();
    // When there are not enough, the check of the configuration says so.
    (void)Allocator::fitUsbPorts(config);
    config.serials = m_serials->serials();
    config.parallelPort = m_parallelPort->isChecked();
    config.lifecycle.startOrder = m_startOrder->value();
    config.lifecycle.startDelaySec = m_startDelay->value();
    config.lifecycle.isProtected = m_protected->isChecked();
    config.lifecycle.pauseAtSleep = m_pauseAtSleep->isChecked();
    config.lifecycle.autoSnapshots = {chosen<SnapshotSchedule>(m_autoSnapshots), m_keepSnapshots->value()};
    config.lifecycle.autostart = m_autostart->isChecked();
    config.lifecycle.shutdownTimeoutSec = m_shutdownTimeout->value();
    config.machine.version = m_machine->currentText();
    m_advanced->apply(config);
    // What does not fit is said before saving.
    (void)m_links->apply(config);
    (void)m_cards->apply(config);
    return config;
}

void SettingsDialog::showMachine()
{
    const Chipset chipset = m_config.machine.chipset;
    fillChoices(m_chipset, {Chipset::Q35, Chipset::I440fx}, chipset);
    // Another chipset needs the name of its newest version, which QEMU tells.
    // A running VM has its variable store open, so what replaces that store has to wait.
    m_chipset->setEnabled(m_qemu.has_value() && !m_running);
    {
        const QSignalBlocker blocker(m_machine);
        m_machine->clear();
        const QLatin1StringView prefix = chipset == Chipset::Q35 ? "pc-q35-"_L1 : "pc-i440fx-"_L1;
        const QList<MachineType> machines = m_qemu ? m_qemu->machines : QList<MachineType>();
        for (const MachineType &machine : machines) {
            if (machine.name.startsWith(prefix) && m_machine->findText(machine.name) < 0) {
                m_machine->addItem(machine.name);
            }
        }
        if (m_machine->findText(m_config.machine.version) < 0) {
            m_machine->addItem(m_config.machine.version);
        }
        m_machine->setCurrentText(m_config.machine.version);
    }
    const bool uefi = m_config.machine.firmware == Firmware::Uefi;
    fillChoices(m_firmware, {Firmware::Bios, Firmware::Uefi}, m_config.machine.firmware);
    {
        const QSignalBlocker secureBlocker(m_secureBoot);
        const QSignalBlocker tpmBlocker(m_tpm);
        const QSignalBlocker outputBlocker(m_soundOutput);
        const QSignalBlocker microphoneBlocker(m_microphone);
        const QSignalBlocker spiceBlocker(m_spiceAgent);
        const QSignalBlocker qemuBlocker(m_qemuAgent);
        m_secureBoot->setChecked(m_config.uefi && m_config.uefi->secureBoot);
        m_tpm->setChecked(m_config.tpm.enabled);
        m_soundOutput->setChecked(m_config.sound.output == SoundOutput::PipeWire);
        m_microphone->setChecked(m_config.sound.microphone);
        m_spiceAgent->setChecked(m_config.agents.spice);
        m_qemuAgent->setChecked(m_config.agents.qemu);
    }
    m_firmware->setEnabled(!m_running);
    m_secureBoot->setEnabled(!m_running && uefi && chipset == Chipset::Q35);
    m_tpm->setEnabled(chipset == Chipset::Q35);
    // There is nothing to reset in a new store.
    m_reset->setEnabled(!m_running && uefi && m_original.uefi.has_value());
    fillChoices(m_sound, Hardware::soundModels(chipset), m_config.sound.model);
    m_soundOutput->setEnabled(m_config.sound.model != SoundModel::None);
    m_microphone->setEnabled(m_soundOutput->isEnabled() && m_soundOutput->isChecked());
    m_addFloppy->setEnabled(chipset == Chipset::I440fx);
    m_advanced->showMachine(m_config.machine);
    // The lists are filled after the pages were made, and can change later.
    DropDown::alignWidths({m_cpuModel});
    DropDown::alignWidths({m_chipset, m_machine, m_clock, m_firmware});
    DropDown::alignWidths({m_video, m_renderer, m_sound, m_usb});
    updateHardwareWarning();
}

void SettingsDialog::changeChipset()
{
    const auto chipset = chosen<Chipset>(m_chipset);
    m_config = config();
    if (!m_qemu || chipset == m_config.machine.chipset) {
        return;
    }
    const VmConfig now = m_config;
    if (m_beforeChipset && m_beforeChipset->machine.chipset == chipset && now == m_afterChipset) {
        // Nothing was changed in between, so everything can be as it was.
        m_config = *m_beforeChipset;
        m_beforeChipset.reset();
    } else {
        VmConfig next = now;
        if (chipset == Chipset::I440fx) {
            next.tpm.enabled = false;
            VmManager::chooseFirmware(next, next.machine.firmware, false);
        } else {
            QStringList order = Allocator::bootOrder(next);
            for (const FloppyConfig &floppy : std::as_const(next.floppies)) {
                order.removeOne(floppy.id);
            }
            next.floppies.clear();
            (void)Allocator::setBootOrder(next, order);
        }
        if (const Status changed = Allocator::changeChipset(next, chipset, m_qemu->newestMachine(chipset)); !changed) {
            showProblem(changed.error().fullText());
        } else {
            m_beforeChipset = now;
            m_config = std::move(next);
        }
    }
    showMachine();
    showDrives();
    showBootOrder();
    showNetwork();
    // The folders have other places now.
    m_folders->setFolders(m_config.sharedFolders);
    m_afterChipset = config();
}

void SettingsDialog::askResetUefi()
{
    Messages::askDangerous(
        this,
        i18nc("@title:window", "Reset UEFI Settings"),
        i18n("The firmware settings of this virtual machine go back to those of a new one: its own boot entries and Secure Boot keys are gone. "
             "The present settings stay in its folder as a backup. This happens when you save the settings."),
        i18nc("@action:button", "Reset"),
        u"edit-reset"_s,
        [this] {
            m_resetUefi = true;
            updateHardwareWarning();
        });
}

void SettingsDialog::showDrives()
{
    const QString selected = m_drives->currentItem() != nullptr ? m_drives->currentItem()->data(0, IdRole).toString() : QString();
    m_drives->clear();
    const auto add = [this, &selected](const QString &id, const QString &label, const QString &icon, const QString &connection, const QString &file) {
        auto *item = new QTreeWidgetItem(m_drives, {label, connection, file.isEmpty() ? i18nc("a CD or floppy drive", "Empty") : file});
        item->setData(0, IdRole, id);
        item->setIcon(0, QIcon::fromTheme(icon));
        item->setToolTip(2, file);
        if (id == selected) {
            m_drives->setCurrentItem(item);
        }
    };
    const auto protectedFile = [](const QString &file, bool readOnly) {
        return readOnly && !file.isEmpty() ? i18nc("a disk image", "%1 (read-only)", file) : file;
    };
    for (const DiskConfig &disk : std::as_const(m_config.disks)) {
        add(disk.id,
            i18nc("a drive, %1 is an identifier such as disk0", "Disk %1", disk.id),
            disk.encrypted ? u"drive-harddisk-encrypted"_s : u"drive-harddisk"_s,
            disk.encrypted ? i18nc("%1 is how a disk is connected, such as SATA", "%1, encrypted", Hardware::label(disk.bus)) : Hardware::label(disk.bus),
            protectedFile(disk.physical ? i18nc("a whole disk, %1 is its name", "Physical disk %1", QFileInfo(disk.file).fileName()) : disk.file,
                          disk.readOnly));
    }
    for (const CdromConfig &cdrom : std::as_const(m_config.cdroms)) {
        add(cdrom.id,
            i18nc("a drive, %1 is an identifier such as cd0", "CD drive %1", cdrom.id),
            u"media-optical"_s,
            Hardware::label(Hardware::cdromBus(m_config.machine.chipset)),
            cdrom.file);
    }
    for (const FloppyConfig &floppy : std::as_const(m_config.floppies)) {
        add(floppy.id,
            i18nc("a drive, %1 is an identifier such as fd0", "Floppy drive %1", floppy.id),
            u"media-floppy"_s,
            QString(),
            protectedFile(floppy.file, floppy.readOnly));
    }
    selectSomething(m_drives);
    m_drives->resizeColumnToContents(1);
    m_drives->resizeColumnToContents(0);
    updateButtons();
}

void SettingsDialog::showBootOrder()
{
    const QSignalBlocker blocker(m_boot);
    m_boot->clear();
    const QStringList order = Allocator::bootOrder(m_config);
    QStringList rest;
    for (const DiskConfig &disk : std::as_const(m_config.disks)) {
        rest.append(disk.id);
    }
    for (const CdromConfig &cdrom : std::as_const(m_config.cdroms)) {
        rest.append(cdrom.id);
    }
    for (const FloppyConfig &floppy : std::as_const(m_config.floppies)) {
        rest.append(floppy.id);
    }
    const auto add = [this](const QString &id, bool used) {
        auto *item = new QListWidgetItem(id, m_boot);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
        item->setCheckState(used ? Qt::Checked : Qt::Unchecked);
        const bool isCd = findById(m_config.cdroms, id) != m_config.cdroms.end();
        const bool isFloppy = findById(m_config.floppies, id) != m_config.floppies.end();
        item->setIcon(QIcon::fromTheme(isCd ? u"media-optical"_s : isFloppy ? u"media-floppy"_s : u"drive-harddisk"_s));
    };
    for (const QString &id : order) {
        add(id, true);
        rest.removeOne(id);
    }
    for (const QString &id : std::as_const(rest)) {
        add(id, false);
    }
    updateButtons();
}

void SettingsDialog::showNetwork()
{
    const QTreeWidgetItem *current = m_network->currentItem();
    const QString selected = current != nullptr ? current->data(0, IdRole).toString() : QString();
    m_network->clear();
    for (const NicConfig &nic : std::as_const(m_config.nics)) {
        auto *item = new QTreeWidgetItem(m_network, {nic.id, Hardware::label(nic.model), nicText(nic)});
        item->setData(0, IdRole, nic.id);
        item->setData(0, ForwardRole, -1);
        item->setIcon(0, QIcon::fromTheme(u"network-wired"_s));
        item->setToolTip(0, nic.mac);
        for (qsizetype i = 0; i < nic.forwards.size(); ++i) {
            auto *forward = new QTreeWidgetItem(item, {i18nc("in a list", "Port forward"), QString(), formatPortForward(nic.forwards.at(i))});
            forward->setData(0, IdRole, nic.id);
            forward->setData(0, ForwardRole, static_cast<int>(i));
        }
        item->setExpanded(true);
        if (nic.id == selected) {
            m_network->setCurrentItem(item);
        }
    }
    selectSomething(m_network);
    m_network->resizeColumnToContents(0);
    m_network->resizeColumnToContents(1);
    updateButtons();
}

void SettingsDialog::updateButtons()
{
    const QTreeWidgetItem *drive = m_drives->currentItem();
    const QString driveId = drive != nullptr ? drive->data(0, IdRole).toString() : QString();
    const auto disk = findById(m_config.disks, driveId);
    const auto cdrom = findById(m_config.cdroms, driveId);
    const auto floppy = findById(m_config.floppies, driveId);
    const bool isDisk = disk != m_config.disks.end();
    const bool isCd = cdrom != m_config.cdroms.end();
    const bool isFloppy = floppy != m_config.floppies.end();
    m_removeDrive->setEnabled(drive != nullptr);
    m_insert->setEnabled(isCd || isFloppy);
    m_eject->setEnabled((isCd && !cdrom->file.isEmpty()) || (isFloppy && !floppy->file.isEmpty()));
    m_writeProtected->setEnabled((isDisk && (Hardware::canBeReadOnly(disk->bus) || disk->readOnly)) || (isFloppy && !floppy->file.isEmpty()));
    m_writeProtected->setChecked((isDisk && disk->readOnly) || (isFloppy && floppy->readOnly));
    m_connection->setEnabled(isDisk);
    m_grow->setEnabled(isDisk && !disk->readOnly && !disk->physical);
    const bool isSaved = isDisk && std::ranges::any_of(m_original.disks, [&](const DiskConfig &present) {
                             return present.id == driveId && present.encrypted;
                         });
    m_changePassword->setVisible(isDisk && disk->encrypted);
    // The new password would not reach an image that is not in the saved settings.
    const bool allSaved = std::ranges::none_of(m_config.disks, [&](const DiskConfig &present) {
        return present.encrypted && std::ranges::none_of(m_original.disks, [&](const DiskConfig &before) {
                   return before.encrypted && before.id == present.id && before.file == present.file;
               });
    });
    m_changePassword->setEnabled(isSaved && allSaved && !m_running);
    m_diskOptions->setVisible(isDisk);
    if (isDisk) {
        m_diskOptions->show(*disk);
        fillMenu(m_connection->menu(), Hardware::diskBuses(m_config.machine.chipset), disk->bus, this, [this, driveId](DiskBus bus) {
            if (const Status changed = Allocator::changeDiskBus(m_config, driveId, bus); !changed) {
                showProblem(changed.error().fullText());
            }
            showDrives();
            updateHardwareWarning();
        });
    }
    if (m_boot != nullptr) {
        m_bootUp->setEnabled(m_boot->currentRow() > 0);
        m_bootDown->setEnabled(m_boot->currentRow() >= 0 && m_boot->currentRow() < m_boot->count() - 1);
    }
    if (m_network != nullptr) {
        const QTreeWidgetItem *item = m_network->currentItem();
        const auto nic = findById(m_config.nics, item != nullptr ? item->data(0, IdRole).toString() : QString());
        const bool isNic = nic != m_config.nics.end();
        const qsizetype place = isNic ? std::distance(m_config.nics.begin(), nic) : -1;
        m_addForward->setEnabled(isNic && nic->backend == NicBackend::Passt);
        m_nicUp->setEnabled(place > 0);
        m_nicDown->setEnabled(isNic && place < m_config.nics.size() - 1);
        m_nicBox->setVisible(isNic);
        if (isNic) {
            m_nicBox->setTitle(nic->id);
            m_cable->setChecked(nic->cable);
            // Elsewhere it does nothing.
            m_vhost->setVisible(nic->backend == NicBackend::Bridge && nic->model == NicModel::VirtioNet);
            m_vhost->setChecked(nic->vhost);
            if (m_mac->text().trimmed().toLower() != nic->mac) {
                m_mac->setText(nic->mac);
            }
            const QSignalBlocker blocker(m_mtu);
            m_mtu->setEnabled(Hardware::canHaveMtu(*nic));
            m_mtu->setValue(nic->mtu == 0 ? Limits::MinMtu - 1 : nic->mtu);
            // Not while the user types a name there.
            if (m_nicLink->link() != VmManager::linkOf(*nic)) {
                m_nicLink->setLink(VmManager::linkOf(*nic));
            }
        }
        m_nicModel->setEnabled(isNic);
        if (isNic) {
            fillMenu(m_nicModel->menu(), Hardware::nicModels(m_config.machine.chipset), nic->model, this, [this, id = nic->id](NicModel model) {
                if (const Status changed = Allocator::changeNicModel(m_config, id, model); !changed) {
                    showProblem(changed.error().fullText());
                }
                showNetwork();
                updateHardwareWarning();
            });
        }
        m_removeNetwork->setEnabled(isNic);
    }
}

void SettingsDialog::updateHardwareWarning()
{
    if (m_advanced == nullptr || m_machine->count() == 0) {
        // Not everything is there yet.
        return;
    }
    const VmConfig next = config();
    QStringList texts;
    if (next.machine.chipset != m_original.machine.chipset) {
        texts.append(
            i18n("Another machine type replaces all hardware the guest sees. An installed system may not start any more, and Microsoft Windows may ask to be "
                 "activated again."));
        if (m_original.tpm.enabled && next.machine.chipset == Chipset::I440fx) {
            texts.append(i18n("i440FX has no TPM and no Secure Boot."));
        }
        if (!m_original.floppies.isEmpty() && next.machine.chipset == Chipset::Q35) {
            texts.append(i18n("Q35 has no floppy drives."));
        }
    } else if (next.machine.version != m_original.machine.version) {
        texts.append(i18n("Another machine version changes the hardware the guest sees. Microsoft Windows may ask to be activated again."));
    }
    if (next.machine.firmware != m_original.machine.firmware) {
        texts.append(i18n("A system that was installed with BIOS does not start with UEFI, and the other way round."));
    } else if (m_resetUefi || (next.uefi && m_original.uefi && next.uefi->secureBoot != m_original.uefi->secureBoot)) {
        texts.append(i18n("The virtual machine gets new UEFI settings. The present ones stay in its folder as a backup."));
    }
    const QStringList order = Allocator::bootOrder(m_original);
    for (const DiskConfig &disk : next.disks) {
        const auto before = std::ranges::find(m_original.disks, disk.id, &DiskConfig::id);
        if (before != m_original.disks.end() && before->bus != disk.bus && order.contains(disk.id) && next.machine.chipset == m_original.machine.chipset) {
            texts.append(i18n("The system on %1 may not start when it has no driver for %2.", disk.id, Hardware::label(disk.bus)));
        }
    }
    if (const QString note = Hardware::startNote(next); !note.isEmpty()) {
        texts.append(note);
    }
    if (next.video.model != m_original.video.model && next.video.model == VideoModel::None) {
        texts.append(i18n("Without a display adapter only the serial console is left, and the system in the guest has to use it."));
    } else if (next.video.model != m_original.video.model) {
        texts.append(i18n("Another display adapter needs another driver in the guest. Without it the screen may stay dark."));
    }
    if (next.sound.output == SoundOutput::PipeWire && m_original.sound.output == SoundOutput::Off) {
        if (const QString silent = HostCheck::soundWarning(next); !silent.isEmpty()) {
            texts.append(silent);
        }
    }
    if (next.smbios != m_original.smbios) {
        texts.append(i18n("Another maker, product or serial number can undo the activation of Microsoft Windows and of other software in the guest."));
    }
    if (next.sound.microphone && !m_original.sound.microphone) {
        texts.append(i18n(
            "The virtual machine can then listen to everything near this computer, for as long as it runs. Only switch this on for a system that you trust."));
    }
    m_hardwareWarning->setText(texts.join(u"<br>"_s));
    m_hardwareWarning->setVisible(!texts.isEmpty());
}

void SettingsDialog::showProblem(const QString &text)
{
    showMessage(KMessageWidget::Error, text);
}

void SettingsDialog::showDone(const QString &text)
{
    showMessage(KMessageWidget::Positive, text);
}

void SettingsDialog::showMessage(KMessageWidget::MessageType type, const QString &text)
{
    const QList<QAction *> actions = m_message->actions();
    for (QAction *action : actions) {
        m_message->removeAction(action);
        action->deleteLater();
    }
    m_message->setMessageType(type);
    m_message->setText(Messages::asRichText(text));
    m_message->show();
}

void SettingsDialog::askNewDisk()
{
    auto *dialog = new QDialog(this);
    dialog->setObjectName("newdisk"_L1);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(i18nc("@title:window", "New Disk"));
    auto *layout = new QVBoxLayout(dialog);
    auto *form = new QFormLayout;
    layout->addLayout(form);
    auto *size = new SizeEdit({SizeEdit::Unit::MiB, SizeEdit::Unit::GiB, SizeEdit::Unit::TiB}, BytesPerMiB, VmManager::MaxDiskBytes, dialog);
    size->setName(i18nc("@label:spinbox", "Size"));
    size->setBytes(DefaultDiskBytes);
    form->addRow(i18nc("@label:spinbox", "Size:"), size);
    auto *encryption = new EncryptionEdit(hasEncryptedDisk(), dialog);
    form->addRow(QString(), encryption);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
    connect(encryption, &EncryptionEdit::changed, buttons, [buttons, encryption] {
        buttons->button(QDialogButtonBox::Ok)->setEnabled(encryption->isComplete());
    });
    connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    layout->addWidget(buttons);
    size->setFocus();
    connect(dialog, &QDialog::accepted, this, [this, size, encryption] {
        VmManager::DiskSource source;
        source.sizeBytes = size->bytes();
        source.encrypt = encryption->isOn();
        if (!encryption->password().isEmpty()) {
            m_diskPassword = encryption->password();
        }
        const std::optional<qint64> space = DiskImport::freeSpace(m_vm.folder);
        if (space && source.sizeBytes > *space) {
            Messages::askDangerous(this,
                                   i18nc("@title:window", "New Disk"),
                                   i18n("Only %1 is free. The disk grows as the guest uses it; when the space runs out, the guest stops.",
                                        KFormat().formatByteSize(static_cast<double>(*space))),
                                   i18nc("@action:button", "Create Anyway"),
                                   u"list-add"_s,
                                   [this, source] {
                                       addDisk(source);
                                   });
            return;
        }
        addDisk(source);
    });
    dialog->open();
}

void SettingsDialog::askGrow()
{
    const QTreeWidgetItem *item = m_drives->currentItem();
    const auto chosen = findById(m_config.disks, item != nullptr ? item->data(0, IdRole).toString() : QString());
    if (chosen == m_config.disks.end()) {
        return;
    }
    // Both functions below get a copy: the list may change while the size is read.
    const DiskConfig &disk = *chosen;
    setBusy(true);
    runInBackground(
        this,
        [disk, vm = m_vm] {
            return VmManager::diskSize(vm, disk);
        },
        [this, disk](const Result<qint64> &present) {
            setBusy(false);
            if (!present) {
                if (present.error().code != ErrorCode::Cancelled) {
                    showProblem(present.error().fullText());
                }
                return;
            }
            auto *dialog = new QDialog(this);
            dialog->setObjectName("growdisk"_L1);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->setWindowTitle(i18nc("@title:window, %1 is an identifier such as disk0", "Grow %1", disk.id));
            auto *layout = new QVBoxLayout(dialog);
            auto *form = new QFormLayout;
            layout->addLayout(form);
            form->addRow(i18nc("@label", "Present size:"), new QLabel(KFormat().formatByteSize(static_cast<double>(*present)), dialog));
            auto *size = new SizeEdit({SizeEdit::Unit::MiB, SizeEdit::Unit::GiB, SizeEdit::Unit::TiB}, BytesPerMiB, VmManager::MaxDiskBytes, dialog);
            size->setName(i18nc("@label:spinbox", "New size"));
            size->setObjectName("newsize"_L1);
            size->setBytes(*present);
            form->addRow(i18nc("@label:spinbox", "New size:"), size);
            auto *note = new QLabel(i18n("This happens at once, also when the settings are cancelled, and a disk cannot be made smaller again. The partitions "
                                         "stay as they are: make them larger in the guest."),
                                    dialog);
            note->setWordWrap(true);
            layout->addWidget(note);
            auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
            QPushButton *grow = buttons->button(QDialogButtonBox::Ok);
            grow->setText(i18nc("@action:button makes a disk larger", "Grow"));
            grow->setIcon(QIcon::fromTheme(u"zoom-in"_s));
            grow->setEnabled(false);
            connect(size, &SizeEdit::bytesChanged, grow, [grow, size, present = *present] {
                grow->setEnabled(size->bytes() > present);
            });
            connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
            connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
            layout->addWidget(buttons);
            size->setFocus();
            connect(dialog, &QDialog::accepted, this, [this, size, disk] {
                growDisk(disk, size->bytes());
            });
            dialog->open();
        });
}

void SettingsDialog::growDisk(const DiskConfig &disk, qint64 sizeBytes)
{
    setBusy(true);
    runInBackground(
        this,
        [vm = m_vm, disk, sizeBytes] {
            return VmManager::growDisk(vm, disk, sizeBytes);
        },
        [this, disk](const Result<qint64> &grown) {
            setBusy(false);
            if (!grown) {
                if (grown.error().code != ErrorCode::Cancelled) {
                    showProblem(grown.error().fullText());
                }
                return;
            }
            showDone(i18n("%1 has a size of %2 now. Make the partitions larger in the guest.", disk.id, KFormat().formatByteSize(static_cast<double>(*grown))));
        });
}

void SettingsDialog::askImport()
{
    auto *dialog = new QFileDialog(this,
                                   i18nc("@title:window", "Copy of a Disk Image"),
                                   {},
                                   i18nc("@item:inlistbox file filter", "Disk images (*.vdi *.vmdk *.vhd *.vhdx *.qcow2 *.raw *.img);;All files (*)"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setFileMode(QFileDialog::ExistingFile);
    connect(dialog, &QFileDialog::fileSelected, this, [this](const QString &file) {
        VmManager::DiskSource source;
        source.kind = VmManager::DiskSource::Kind::Import;
        source.file = file;
        askConfirmRaw(source);
    });
    dialog->open();
}

void SettingsDialog::askInPlace()
{
    auto *dialog = new QFileDialog(this,
                                   i18nc("@title:window", "Existing Disk Image"),
                                   {},
                                   i18nc("@item:inlistbox file filter", "Disk images (*.qcow2 *.raw *.img);;All files (*)"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setFileMode(QFileDialog::ExistingFile);
    connect(dialog, &QFileDialog::fileSelected, this, [this](const QString &file) {
        VmManager::DiskSource source;
        source.kind = VmManager::DiskSource::Kind::UseInPlace;
        source.file = file;
        askConfirmRaw(source);
    });
    dialog->open();
}

void SettingsDialog::offerFolder(const QString &path)
{
    setCurrentPage(m_foldersPage);
    addFolder(path);
}

void SettingsDialog::offerImage(const QString &file)
{
    setCurrentPage(m_drivesPage);
    VmManager::DiskSource source;
    source.kind = VmManager::DiskSource::Kind::Import;
    source.file = file;
    if (!file.endsWith(".qcow2"_L1, Qt::CaseInsensitive)) {
        askConfirmRaw(source);
        return;
    }
    // QEMU works with this format directly, so there is a choice (O5 of spec 013).
    auto *dialog = new QDialog(this);
    dialog->setObjectName("offerimage"_L1);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(i18nc("@title:window", "Add a Disk Image"));
    auto *layout = new QVBoxLayout(dialog);
    auto *name = new QLabel(file, dialog);
    name->setTextFormat(Qt::PlainText);
    name->setWordWrap(true);
    layout->addWidget(name);
    auto *inPlace = new QRadioButton(i18nc("@option:radio", "Use this file itself"), dialog);
    inPlace->setObjectName("inplace"_L1);
    inPlace->setToolTip(i18nc("@info:tooltip", "The virtual machine changes the file, which stays where it is"));
    inPlace->setChecked(true);
    layout->addWidget(inPlace);
    auto *copy = new QRadioButton(i18nc("@option:radio", "Use a copy"), dialog);
    copy->setObjectName("copy"_L1);
    copy->setToolTip(i18nc("@info:tooltip", "The file stays as it is. The copy goes into the folder of the virtual machine"));
    layout->addWidget(copy);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
    connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    layout->addWidget(buttons);
    connect(dialog, &QDialog::accepted, this, [this, source, inPlace]() mutable {
        if (inPlace->isChecked()) {
            source.kind = VmManager::DiskSource::Kind::UseInPlace;
        }
        askConfirmRaw(source);
    });
    dialog->open();
}

void SettingsDialog::askPhysical()
{
    auto *dialog = new PhysicalDiskDialog(PhysicalDisks::read(HostUse::thisComputer()), this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &PhysicalDiskDialog::chosen, this, [this](const PhysicalDisks::Disk &disk, bool readOnly) {
        VmManager::DiskSource source;
        source.kind = VmManager::DiskSource::Kind::Physical;
        source.file = disk.lastingName;
        source.identity = disk.identity;
        addDisk(source, readOnly);
    });
    dialog->open();
}

void SettingsDialog::askWritable(DiskConfig disk)
{
    // The mark comes back until the user agreed.
    showDrives();
    disk.readOnly = false;
    Messages::askDangerous(this,
                           i18nc("@title:window", "Physical Disk"),
                           i18n("%1 Do you want that?", PhysicalDisks::consequence(disk, PhysicalDisks::read(HostUse::thisComputer()))),
                           i18nc("@action:button", "Allow Changes"),
                           u"document-edit"_s,
                           [this, id = disk.id] {
                               if (const auto found = findById(m_config.disks, id); found != m_config.disks.end()) {
                                   found->readOnly = false;
                                   showDrives();
                               }
                           });
}

void SettingsDialog::askConfirmRaw(const VmManager::DiskSource &source)
{
    setBusy(true);
    runInBackground(
        this,
        [file = source.file] {
            return DiskImport::inspect(Paths::qemuImgBinary(), file);
        },
        [this, source](const Result<ImageInfo> &info) {
            setBusy(false);
            if (!info) {
                showProblem(info.error().fullText());
                return;
            }
            VmManager::DiskSource known = source;
            known.format = info->format;
            const auto add = [this](const VmManager::DiskSource &disk) {
                if (disk.kind == VmManager::DiskSource::Kind::Import) {
                    askEncryption(disk);
                } else {
                    addDisk(disk);
                }
            };
            if (info->format != u"raw"_s) {
                add(known);
                return;
            }
            Messages::askDangerous(this,
                                   i18nc("@title:window", "Unknown Format"),
                                   i18n("%1 was not recognised as a disk image. Go on only when you know that it holds plain disk content.", source.file),
                                   i18nc("@action:button", "It Is Plain Disk Content"),
                                   u"dialog-ok"_s,
                                   [add, known] {
                                       add(known);
                                   });
        });
}

bool SettingsDialog::hasEncryptedDisk() const
{
    return std::ranges::any_of(m_config.disks, &DiskConfig::encrypted);
}

void SettingsDialog::askEncryption(const VmManager::DiskSource &source)
{
    auto *dialog = new QDialog(this);
    dialog->setObjectName("importdisk"_L1);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(i18nc("@title:window", "Copy of a Disk Image"));
    auto *layout = new QVBoxLayout(dialog);
    auto *file = new QLabel(i18n("%1 is copied into the folder of the virtual machine, and stays as it is.", source.file), dialog);
    file->setTextFormat(Qt::PlainText);
    file->setWordWrap(true);
    layout->addWidget(file);
    auto *encryption = new EncryptionEdit(hasEncryptedDisk(), dialog);
    layout->addWidget(encryption);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
    connect(encryption, &EncryptionEdit::changed, buttons, [buttons, encryption] {
        buttons->button(QDialogButtonBox::Ok)->setEnabled(encryption->isComplete());
    });
    connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    layout->addWidget(buttons);
    connect(dialog, &QDialog::accepted, this, [this, source, encryption] {
        VmManager::DiskSource copy = source;
        copy.encrypt = encryption->isOn();
        if (!encryption->password().isEmpty()) {
            m_diskPassword = encryption->password();
        }
        addDisk(copy);
    });
    dialog->open();
}

void SettingsDialog::askNewPassword()
{
    auto *dialog = new KNewPasswordDialog(this);
    dialog->setObjectName("newdiskpassword"_L1);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(i18nc("@title:window", "New Password"));
    dialog->setPrompt(
        i18n("The new password for all encrypted disks of this virtual machine. It is set at once, also when the settings are cancelled. Nobody can read "
             "the disks without it, and there is no way to find it again."));
    dialog->setMinimumPasswordLength(DiskKey::MinCharacters);
    dialog->setMaximumPasswordLength(DiskKey::MaxCharacters);
    connect(dialog, &KNewPasswordDialog::newPassword, this, &SettingsDialog::changePassword);
    dialog->open();
}

void SettingsDialog::changePassword(const QString &password)
{
    setBusy(true);
    runInBackground(
        this,
        [vm = m_vm, password]() -> Status {
            const Result<QStringList> changed = EncryptedDisks::changePassword(vm, password);
            if (!changed) {
                return fail(changed.error());
            }
            // In any case: the new one counts now.
            const Status written = Wallet::has(vm.config->uuid) ? Wallet::write(vm.config->uuid, password) : Status{};
            return changed->isEmpty() ? written : fail(EncryptedDisks::oldStillOpens(*changed));
        },
        [this](const Status &changed) {
            // The next question asks for the new one.
            m_diskPassword.clear();
            // The settings have another revision now, and nothing else in them changed.
            if (const Result<VmConfig> present = VmStore::load(m_vm.folder)) {
                VmConfig before = m_original;
                before.revision = present->revision;
                if (before == *present) {
                    m_original.revision = present->revision;
                    m_config.revision = present->revision;
                    m_vm.config = m_original;
                }
            }
            setBusy(false);
            if (changed) {
                showDone(i18n("The encrypted disks have the new password now."));
            } else if (changed.error().code != ErrorCode::Cancelled) {
                showProblem(changed.error().fullText());
            }
        });
}

void SettingsDialog::addDisk(const VmManager::DiskSource &source, bool readOnly)
{
    m_task = std::make_unique<TaskHandle>();
    auto *progress = new QProgressDialog(this);
    progress->setWindowModality(Qt::WindowModal);
    progress->setMinimumDuration(400);
    progress->setAutoReset(false);
    progress->setAutoClose(false);
    progress->setLabelText(i18n("Preparing the disk…"));
    progress->setRange(0, source.kind == VmManager::DiskSource::Kind::Import ? 100 : 0);
    connect(m_task.get(), &TaskHandle::progressed, progress, &QProgressDialog::setValue);
    connect(progress, &QProgressDialog::canceled, m_task.get(), &TaskHandle::cancel);
    setBusy(true);

    struct Outcome {
        VmConfig config;
        Result<VmManager::AddedDisk> disk;
        /// Known to be right, so that saving does not ask again.
        QString password;
    };
    runInBackground(
        this,
        [config = m_config, folder = m_vm.folder, source, readOnly, password = m_diskPassword, control = m_task->control()]() mutable {
            const DiskKey::Scope key(password);
            Result<VmManager::AddedDisk> disk = VmManager::addDisk(config, folder, source, Profiles::diskBusFor(config), readOnly, control);
            if (disk && disk->createdFile && control.isCancelled()) {
                // Cancelled at the last moment, or the dialog is gone.
                QFile::remove(disk->imagePath);
                disk = fail(ErrorCode::Cancelled, i18n("Adding the disk was cancelled."));
            }
            const bool isKnown = disk && CommandLine::needsDiskKey(config);
            return Outcome{std::move(config), std::move(disk), isKnown ? QString::fromUtf8(DiskKey::current().value_or(QByteArray())) : QString()};
        },
        [this, progress](const Outcome &outcome) {
            const bool cancelled = m_task->isCancelled();
            m_task.reset();
            progress->deleteLater();
            setBusy(false);
            m_diskPassword = outcome.password;
            if (!outcome.disk) {
                if (!cancelled && outcome.disk.error().code != ErrorCode::Cancelled) {
                    showProblem(outcome.disk.error().fullText());
                }
                return;
            }
            if (outcome.disk->createdFile) {
                m_newImages.append(outcome.disk->imagePath);
            }
            m_config = outcome.config;
            showDrives();
            showBootOrder();
        });
}

void SettingsDialog::addCdrom()
{
    const Result<CdromConfig> cdrom = Allocator::newCdrom(m_config);
    if (!cdrom) {
        showProblem(cdrom.error().fullText());
        return;
    }
    m_config.cdroms.append(*cdrom);
    showDrives();
    showBootOrder();
}

void SettingsDialog::addFloppy()
{
    const Result<FloppyConfig> floppy = Allocator::newFloppy(m_config);
    if (!floppy) {
        showProblem(floppy.error().fullText());
        return;
    }
    m_config.floppies.append(*floppy);
    showDrives();
    showBootOrder();
}

void SettingsDialog::askMedium()
{
    const QTreeWidgetItem *current = m_drives->currentItem();
    const bool floppy = current != nullptr && findById(m_config.floppies, current->data(0, IdRole).toString()) != m_config.floppies.end();
    auto *dialog = new QFileDialog(this,
                                   floppy ? i18nc("@title:window", "Insert Floppy Disk") : i18nc("@title:window", "Insert CD"),
                                   {},
                                   floppy ? i18nc("@item:inlistbox file filter", "Floppy images (*.img *.ima *.vfd *.flp);;All files (*)")
                                          : i18nc("@item:inlistbox file filter", "ISO files (*.iso *.ISO *.img);;All files (*)"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setFileMode(QFileDialog::ExistingFile);
    connect(dialog, &QFileDialog::fileSelected, this, &SettingsDialog::changeMedium);
    dialog->open();
}

void SettingsDialog::changeMedium(const QString &file)
{
    const QTreeWidgetItem *current = m_drives->currentItem();
    const QString id = current != nullptr ? current->data(0, IdRole).toString() : QString();
    const QString stored = file.isEmpty() ? QString() : VmStore::storablePath(m_vm.folder, QDir::cleanPath(file));
    if (const auto cdrom = findById(m_config.cdroms, id); cdrom != m_config.cdroms.end()) {
        cdrom->file = stored;
    }
    if (const auto floppy = findById(m_config.floppies, id); floppy != m_config.floppies.end()) {
        const bool readOnly = !file.isEmpty() && !QFileInfo(file).isWritable();
        if (const Status usable = file.isEmpty() ? Status() : GuestControl::checkFloppyImage(file, readOnly); !usable) {
            showProblem(usable.error().fullText());
            return;
        }
        floppy->file = stored;
        floppy->readOnly = readOnly;
    }
    showDrives();
}

void SettingsDialog::removeDrive()
{
    const QTreeWidgetItem *current = m_drives->currentItem();
    if (current == nullptr) {
        return;
    }
    const QString id = current->data(0, IdRole).toString();
    if (const auto disk = findById(m_config.disks, id); disk != m_config.disks.end()) {
        m_config.disks.erase(disk);
        Allocator::dropUnusedController(m_config);
    }
    if (const auto cdrom = findById(m_config.cdroms, id); cdrom != m_config.cdroms.end()) {
        m_config.cdroms.erase(cdrom);
    }
    if (const auto floppy = findById(m_config.floppies, id); floppy != m_config.floppies.end()) {
        m_config.floppies.erase(floppy);
    }
    showDrives();
    showBootOrder();
}

void SettingsDialog::moveBoot(int offset)
{
    const int row = m_boot->currentRow();
    const int target = row + offset;
    if (row < 0 || target < 0 || target >= m_boot->count()) {
        return;
    }
    {
        const QSignalBlocker blocker(m_boot);
        m_boot->insertItem(target, m_boot->takeItem(row));
        m_boot->setCurrentRow(target);
    }
    readBootOrder();
    updateButtons();
}

void SettingsDialog::readBootOrder()
{
    QStringList order;
    for (int row = 0; row < m_boot->count(); ++row) {
        const QListWidgetItem *item = m_boot->item(row);
        if (item->checkState() == Qt::Checked) {
            order.append(item->text());
        }
    }
    if (const Status changed = Allocator::setBootOrder(m_config, order); !changed) {
        showProblem(changed.error().fullText());
    }
}

void SettingsDialog::moveNic(int offset)
{
    const QTreeWidgetItem *current = m_network->currentItem();
    const QString id = current != nullptr ? current->data(0, IdRole).toString() : QString();
    const auto nic = findById(m_config.nics, id);
    if (nic == m_config.nics.end()) {
        return;
    }
    if (const Status moved = Allocator::moveNic(m_config, id, std::distance(m_config.nics.begin(), nic) + offset); !moved) {
        showProblem(moved.error().fullText());
    }
    showNetwork();
    updateHardwareWarning();
}

void SettingsDialog::addForward()
{
    const QTreeWidgetItem *current = m_network->currentItem();
    if (current == nullptr) {
        return;
    }
    auto *dialog = new QInputDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(i18nc("@title:window", "Add Port Forward"));
    dialog->setLabelText(
        i18n("Protocol, port on this computer and port in the guest, such as tcp:2222:22.\nTo listen on another address than 127.0.0.1: tcp:0.0.0.0:8080:80."));
    dialog->setTextValue(u"tcp:2222:22"_s);
    connect(dialog, &QInputDialog::textValueSelected, this, [this, id = current->data(0, IdRole).toString()](const QString &text) {
        const Result<PortForward> forward = parsePortForward(text.trimmed());
        if (!forward) {
            showProblem(forward.error().fullText());
            return;
        }
        VmConfig next = m_config;
        const auto nic = findById(next.nics, id);
        if (nic == next.nics.end()) {
            return;
        }
        nic->forwards.append(*forward);
        if (const Status valid = next.check(); !valid) {
            showProblem(valid.error().fullText());
            return;
        }
        m_config = std::move(next);
        showNetwork();
    });
    dialog->open();
}

void SettingsDialog::removeNetworkItem()
{
    const QTreeWidgetItem *current = m_network->currentItem();
    if (current == nullptr) {
        return;
    }
    const auto nic = findById(m_config.nics, current->data(0, IdRole).toString());
    if (nic == m_config.nics.end()) {
        return;
    }
    const int forward = current->data(0, ForwardRole).toInt();
    if (forward >= 0 && forward < nic->forwards.size()) {
        nic->forwards.removeAt(forward);
    } else {
        m_config.nics.erase(nic);
    }
    showNetwork();
}

void SettingsDialog::setBusy(bool busy)
{
    button(QDialogButtonBox::Ok)->setEnabled(!busy);
    pageWidget()->setEnabled(!busy);
}

void SettingsDialog::accept()
{
    if (button(QDialogButtonBox::Ok)->isEnabled()) {
        askAndSave();
    }
}

void SettingsDialog::askAndSave()
{
    if (!m_original.tpm.enabled || config().tpm.enabled) {
        save();
        return;
    }
    Messages::askDangerous(
        this,
        i18nc("@title:window", "Remove the TPM"),
        i18n(
            "Without the TPM, a disk that is encrypted with BitLocker needs its recovery key. Keys that the system stored in the TPM cannot be used any more."),
        i18nc("@action:button", "Remove the TPM"),
        u"edit-delete"_s,
        [this] {
            save();
        });
}

void SettingsDialog::save()
{
    // First of all: text that cannot be read is not in the configuration, and would be lost without a word.
    if (const QString problem = m_advanced->problem(); !problem.isEmpty()) {
        showProblem(problem);
        return;
    }
    VmConfig next = config();
    if (const Status links = m_links->apply(next); !links) {
        showProblem(links.error().fullText());
        return;
    }
    if (const Status cards = m_cards->apply(next); !cards) {
        showProblem(cards.error().fullText());
        return;
    }
    if (next == m_original && !m_resetUefi) {
        KPageDialog::accept();
        return;
    }
    for (const NicConfig &nic : std::as_const(next.nics)) {
        if (const Status link = VmManager::checkLink(VmManager::linkOf(nic)); !link) {
            showProblem(nic.id + u": "_s + link.error().fullText());
            return;
        }
    }
    if (const Status valid = next.check(); !valid) {
        showProblem(valid.error().fullText());
        return;
    }
    m_message->hide();
    setBusy(true);
    struct Outcome {
        Status saved;
        /// What did not work although the settings were saved, such as the start at login.
        Status afterwards;
        bool changedElsewhere = false;
        /// Changes for which the running VM has to be started again, and why.
        QStringList waiting;
    };
    // From here on the images belong to the configuration being saved. When the dialog goes
    // away meanwhile, its destructor must not remove them.
    const QStringList images = std::exchange(m_newImages, {});
    runInBackground(
        this,
        [next,
         vm = m_vm,
         running = m_running,
         before = m_original,
         reset = m_resetUefi,
         folder = m_vm.folder,
         images,
         password = m_diskPassword,
         otherSchedule = next.lifecycle.autoSnapshots.schedule != m_original.lifecycle.autoSnapshots.schedule,
         turnedOn = next.lifecycle.autostart && !m_original.lifecycle.autostart]() mutable {
            const DiskKey::Scope key(password);
            Outcome outcome;
            const qint64 revision = next.revision;
            outcome.saved = VmManager::saveSettings(folder, before, next, reset);
            if (!outcome.saved) {
                const Result<VmConfig> onDisk = VmStore::load(folder);
                outcome.changedElsewhere = onDisk && onDisk->revision != revision;
                return outcome;
            }
            // What a running VM can take, it gets right away (PLUG-1, NIC-13).
            if (running) {
                vm.config = next;
                if (const Result<HotplugReport> report = Hotplug::apply(vm)) {
                    outcome.waiting = report->waiting;
                } else {
                    outcome.afterwards = fail(report.error());
                }
            }
            // Disks that were added and removed again in this dialog.
            for (const QString &image : images) {
                const bool used = std::ranges::any_of(next.disks, [&](const DiskConfig &disk) {
                    return VmStore::resolvePath(folder, disk.file) == image;
                });
                if (!used) {
                    QFile::remove(image);
                }
            }
            if (turnedOn && !Autostart::isEnabled()) {
                outcome.afterwards = Autostart::enable();
            }
            if (otherSchedule) {
                const Result<Inventory> now = Inventory::load();
                const Status fitted = now ? AutoSnapshots::fitTimer(now->discovery.vms) : Status(fail(now.error()));
                outcome.afterwards = outcome.afterwards ? fitted : outcome.afterwards;
            }
            return outcome;
        },
        [this, images](const Outcome &outcome) {
            setBusy(false);
            if (!outcome.saved) {
                m_newImages = images;
                m_diskPassword.clear();
                if (outcome.saved.error().code != ErrorCode::Cancelled) {
                    showProblem(outcome.saved.error().fullText());
                }
                if (outcome.changedElsewhere) {
                    auto *again = new QAction(QIcon::fromTheme(u"view-refresh"_s), i18nc("@action:button", "Reload"), m_message);
                    again->setObjectName("reload"_L1);
                    again->setToolTip(i18nc("@info:tooltip", "Drops the changes made here and shows the present settings"));
                    connect(again, &QAction::triggered, this, &SettingsDialog::reload);
                    m_message->addAction(again);
                }
                return;
            }
            Q_EMIT saved();
            if (!outcome.afterwards) {
                Messages::showError(parentWidget(), outcome.afterwards.error());
            } else if (!outcome.waiting.isEmpty()) {
                Messages::showInformation(parentWidget(),
                                          i18nc("@title:window", "Settings Saved"),
                                          i18n("This waits until the virtual machine is started again:") + u"\n\n"_s + outcome.waiting.join(u'\n'));
            }
            KPageDialog::accept();
        });
}

void SettingsDialog::reload()
{
    m_message->hide();
    setBusy(true);
    runInBackground(
        this,
        [folder = m_vm.folder] {
            return VmStore::load(folder);
        },
        [this](const Result<VmConfig> &config) {
            setBusy(false);
            if (!config) {
                showProblem(config.error().fullText());
                return;
            }
            discardNewImages();
            load(*config);
        });
}

void SettingsDialog::reject()
{
    if (m_task) {
        m_task->cancel();
    }
    KPageDialog::reject();
}

void SettingsDialog::discardNewImages()
{
    // Only images this dialog made itself, and that no configuration refers to.
    for (const QString &image : std::as_const(m_newImages)) {
        QFile::remove(image);
    }
    m_newImages.clear();
}

} // namespace PlasmaVm
