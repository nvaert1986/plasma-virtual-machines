// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "newvmwizard.h"

#include "profile/appliances.h"
#include "profile/profile.h"

#include "choices.h"
#include "config/hardware.h"
#include "diskpassword.h"
#include "dropdown.h"
#include "firststartedit.h"
#include "formgroups.h"
#include "hints.h"
#include "host/hostcheck.h"
#include "linuxinstalledit.h"
#include "messages.h"
#include "networklinkedit.h"
#include "osselector.h"
#include "processorfields.h"
#include "sizeedit.h"
#include "stepspages.h"
#include "storage/diskimport.h"
#include "taskhandle.h"
#include "unattendededit.h"
#include "util/background.h"
#include "util/fileio.h"
#include "util/paths.h"

#include <KConfigGroup>
#include <KFormat>
#include <KLineEdit>
#include <KLocalizedString>
#include <KMessageWidget>
#include <KSharedConfig>
#include <KUrlRequester>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QSpinBox>
#include <QStandardPaths>
#include <QStyle>
#include <QVBoxLayout>

#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr qint64 BytesPerMiB = 1024LL * 1024;
constexpr int CheckDelayMs = 150;

/// Where the wizard remembers the ISO file with drivers (WIZ-9).
KConfigGroup wizardConfig()
{
    return KSharedConfig::openConfig()->group(u"NewVirtualMachine"_s);
}

constexpr QLatin1StringView DriversIsoKey("DriversIso");

/// For screen readers: the label of the form belongs to the whole field, not to its parts.
void nameParts(KUrlRequester *field, const QString &name)
{
    field->lineEdit()->setAccessibleName(name);
    field->button()->setAccessibleName(i18nc("@action:button %1 is what the file is for", "%1: choose", name));
}

KMessageWidget *makeMessage(QWidget *parent, const QString &objectName)
{
    auto *message = new KMessageWidget(parent);
    message->setObjectName(objectName);
    message->setCloseButtonVisible(false);
    message->setWordWrap(true);
    message->hide();
    return message;
}

void showMessage(KMessageWidget *message, KMessageWidget::MessageType type, const QString &text)
{
    if (text.isEmpty()) {
        message->hide();
        return;
    }
    message->setMessageType(type);
    message->setText(Messages::asRichText(text));
    message->show();
}

} // namespace

NewVmWizard::NewVmWizard(QWidget *parent)
    : KAssistantDialog(new StepsPages, parent)
{
    setFaceType(KPageDialog::List);
    setWindowTitle(i18nc("@title:window", "New Virtual Machine"));
    // There is no help to show.
    button(QDialogButtonBox::Help)->hide();
    buildSourcePage();
    buildSystemPage();
    buildInstallationPage();
    buildFirstStartPage();
    buildHardwarePage();
    buildDevicesPage();
    buildSummaryPage();
    m_checkTimer.setSingleShot(true);
    m_checkTimer.setInterval(CheckDelayMs);
    connect(&m_checkTimer, &QTimer::timeout, this, &NewVmWizard::check);
    connect(this, &KPageDialog::currentPageChanged, this, [this](KPageWidgetItem *current) {
        if (current == m_systemPage) {
            m_system->setFocus();
        }
        if (current == m_summaryPage) {
            updateSummary();
        }
    });

    // Both take a moment: the database of operating systems and the known machines.
    m_system->setEnabled(false);
    runInBackground(this, &OsList::all, [this](const QList<OsEntry> &entries) {
        m_system->setEntries(entries);
        m_system->setEnabled(true);
        if (m_info && m_info->system) {
            m_system->setCurrentId(m_info->system->id);
        } else if (m_system->currentId().isEmpty()) {
            m_system->setCurrentId(u"linux"_s);
        }
        systemChanged();
    });
    runInBackground(this, &Inventory::load, [this](const Result<Inventory> &inventory) {
        if (inventory && m_location->text().isEmpty()) {
            m_defaultLocation = inventory->defaultLocation();
            m_location->setText(m_defaultLocation);
        }
    });
    sourceChanged();
    // The list of steps is short, so there is nothing to search.
    const QList<QLineEdit *> edits = pageWidget()->findChildren<QLineEdit *>(Qt::FindDirectChildrenOnly);
    for (QLineEdit *edit : edits) {
        edit->hide();
    }
    resize(960, 700);
    // Not on Cancel, where the dialog would put it while Next is not possible yet.
    m_file->lineEdit()->setFocus();
}

NewVmWizard::~NewVmWizard() = default;

void NewVmWizard::buildSourcePage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    auto *group = new QButtonGroup(page);
    auto *choices = new QGridLayout;
    choices->setColumnStretch(1, 1);
    choices->setHorizontalSpacing(12);
    layout->addLayout(choices);
    const auto add = [&](const QString &iconName, const QString &text, const QString &explanation, const QString &objectName) {
        auto *button = new QRadioButton(text, page);
        auto *icon = new QLabel(page);
        icon->setPixmap(QIcon::fromTheme(iconName).pixmap(32, 32));
        auto *hint = new QLabel(explanation, page);
        hint->setWordWrap(true);
        hint->setForegroundRole(QPalette::PlaceholderText);
        hint->setIndent(button->style()->pixelMetric(QStyle::PM_ExclusiveIndicatorWidth) + button->style()->pixelMetric(QStyle::PM_RadioButtonLabelSpacing));
        button->setAccessibleDescription(explanation);
        const int row = choices->rowCount();
        choices->addWidget(icon, row, 0, 2, 1, Qt::AlignCenter);
        choices->addWidget(button, row, 1);
        choices->addWidget(hint, row + 1, 1);
        choices->setRowMinimumHeight(row + 2, 10);
        button->setObjectName(objectName);
        group->addButton(button);
        connect(button, &QRadioButton::toggled, this, [this](bool on) {
            if (on) {
                sourceChanged();
            }
        });
        return button;
    };
    const QSignalBlocker blocker(this);
    m_isoButton = add(u"media-optical"_s,
                      i18nc("@option:radio", "Install from an ISO file"),
                      i18n("The usual way for a new system. The file goes into the CD drive."),
                      u"iso"_s);
    m_importButton = add(u"edit-copy"_s,
                         i18nc("@option:radio", "Copy an existing disk image"),
                         i18n("From VirtualBox, VMware, Hyper-V or QEMU: VDI, VMDK, VHD, VHDX, qcow2 or raw. The original stays as it is."),
                         u"import"_s);
    m_inPlaceButton = add(u"drive-harddisk"_s,
                          i18nc("@option:radio", "Use an existing disk image where it is"),
                          i18n("For qcow2 and raw. The virtual machine writes into the file itself."),
                          u"inplace"_s);
    m_emptyButton = add(u"document-new"_s, i18nc("@option:radio", "Start empty"), i18n("With an empty disk and an empty CD drive, to fill later."), u"empty"_s);

    m_file = new KUrlRequester(page);
    m_file->setObjectName("file"_L1);
    m_file->setMode(KFile::File | KFile::ExistingOnly | KFile::LocalOnly);
    connect(m_file, &KUrlRequester::textChanged, this, &NewVmWizard::sourceChanged);
    nameParts(m_file, i18nc("@label:chooser", "File"));
    layout->addWidget(m_file);
    m_confirmRaw = new QCheckBox(i18nc("@option:check", "This file holds plain (raw) disk content"), page);
    m_confirmRaw->setObjectName("confirmraw"_L1);
    m_confirmRaw->hide();
    connect(m_confirmRaw, &QCheckBox::toggled, this, [this] {
        updateSourcePage();
        scheduleCheck();
    });
    layout->addWidget(m_confirmRaw);
    m_sourceMessage = makeMessage(page, u"sourcemessage"_s);
    layout->addWidget(m_sourceMessage);
    buildConnectionBefore(page);
    layout->addWidget(m_beforeArea);
    layout->addStretch();

    m_sourcePage = addPage(page, i18nc("@title:tab", "Source"));
    m_sourcePage->setHeader(i18nc("@title", "What should the virtual machine start from?"));
    m_sourcePage->setIcon(QIcon::fromTheme(u"media-optical"_s));
    const QSignalBlocker isoBlocker(m_isoButton);
    m_isoButton->setChecked(true);
}

/// The question which connection the disk had (WIZ-13). The system on it often has no driver for another one.
void NewVmWizard::buildConnectionBefore(QWidget *page)
{
    m_beforeArea = new QWidget(page);
    auto *form = new QFormLayout(m_beforeArea);
    form->setContentsMargins({});
    m_before = new DropDown(m_beforeArea);
    m_before->setObjectName("connectionbefore"_L1);
    m_before->addItem(i18nc("@item:inlistbox the connection that a disk had", "I do not know"));
    constexpr std::array Connections{DiskBus::Sata,
                                     DiskBus::VirtioBlk,
                                     DiskBus::VirtioScsi,
                                     DiskBus::Nvme,
                                     DiskBus::Ide,
                                     DiskBus::LsiSas,
                                     DiskBus::Lsi53c895a,
                                     DiskBus::MegaSas,
                                     DiskBus::Pvscsi};
    for (const DiskBus bus : Connections) {
        m_before->addItem(Hardware::label(bus), static_cast<int>(bus));
    }
    form->addRow(i18nc("@label:listbox", "Connection until now:"), m_before);
    auto *hint =
        new QLabel(i18n("How the disk was connected in the other program, where it is also called bus or controller. A system often does not start "
                        "from another connection. In virt-manager, \"VirtIO\" is VirtIO Block. For a cloud image, or a virtual machine of generation 2 "
                        "of Hyper-V, leave it at \"I do not know\"."),
                   m_beforeArea);
    hint->setWordWrap(true);
    hint->setForegroundRole(QPalette::PlaceholderText);
    hint->setAlignment(Qt::AlignTop | Qt::AlignLeading);
    m_before->setAccessibleDescription(hint->text());
    form->addRow(QString(), hint);
    connect(m_before, &QComboBox::currentIndexChanged, this, [this] {
        // The last answer counts, also after a choice on the page with devices.
        m_edited.remove(Choice::Disk);
        applyHardware();
    });
}

void NewVmWizard::buildSystemPage()
{
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    auto *form = new QFormLayout;
    layout->addLayout(form);
    m_system = new OsSelector(page);
    m_system->setObjectName("system"_L1);
    connect(m_system, &OsSelector::currentChanged, this, &NewVmWizard::systemChanged);
    form->addRow(i18nc("@label:listbox", "System:"), m_system);
    m_name = new QLineEdit(page);
    m_name->setObjectName("name"_L1);
    connect(m_name, &QLineEdit::textChanged, this, &NewVmWizard::scheduleCheck);
    form->addRow(i18nc("@label:textbox", "Name:"), m_name);
    m_location = new KUrlRequester(page);
    m_location->setObjectName("location"_L1);
    m_location->setMode(KFile::Directory | KFile::LocalOnly);
    connect(m_location, &KUrlRequester::textChanged, this, &NewVmWizard::scheduleCheck);
    nameParts(m_location, i18nc("@label:chooser", "Create in"));
    form->addRow(i18nc("@label:chooser", "Create in:"), m_location);
    m_nameMessage = makeMessage(page, u"namemessage"_s);
    layout->addWidget(m_nameMessage);
    layout->addStretch();
    m_systemPage = addPage(page, i18nc("@title:tab", "System and Name"));
    m_systemPage->setHeader(i18nc("@title", "Which system will run in it, and what is it called?"));
    m_systemPage->setIcon(QIcon::fromTheme(u"computer"_s));
    setValid(m_systemPage, false);
}

void NewVmWizard::buildInstallationPage()
{
    auto *area = new QScrollArea;
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    auto *page = new QWidget;
    area->setWidget(page);
    auto *layout = new QVBoxLayout(page);
    m_unattended = new UnattendedEdit(page);
    layout->addWidget(m_unattended);
    m_linuxInstall = new LinuxInstallEdit(page);
    layout->addWidget(m_linuxInstall);
    layout->addStretch();
    connect(m_unattended, &UnattendedEdit::changed, this, &NewVmWizard::updateInstallationPage);
    connect(m_unattended, &UnattendedEdit::saveRequested, this, &NewVmWizard::saveAnswers);
    connect(m_name, &QLineEdit::textChanged, m_unattended, &UnattendedEdit::setVmName);
    connect(m_linuxInstall, &LinuxInstallEdit::changed, this, &NewVmWizard::updateInstallationPage);
    connect(m_name, &QLineEdit::textChanged, m_linuxInstall, &LinuxInstallEdit::setVmName);
    m_installationPage = addPage(area, i18nc("@title:tab", "Installation"));
    m_installationPage->setHeader(i18nc("@title", "Does the system install itself?"));
    m_installationPage->setIcon(QIcon::fromTheme(u"system-software-install"_s));
    setAppropriate(m_installationPage, false);
}

/// For a disk image with a system on it, which can be one with cloud-init.
void NewVmWizard::buildFirstStartPage()
{
    auto *area = new QScrollArea;
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    auto *page = new QWidget;
    area->setWidget(page);
    auto *layout = new QVBoxLayout(page);
    m_firstStart = new FirstStartEdit(true, page);
    layout->addWidget(m_firstStart);
    layout->addStretch();
    connect(m_firstStart, &FirstStartEdit::changed, this, &NewVmWizard::updateInstallationPage);
    connect(m_name, &QLineEdit::textChanged, m_firstStart, &FirstStartEdit::setVmName);
    m_firstStartPage = addPage(area, i18nc("@title:tab", "First Start"));
    m_firstStartPage->setHeader(i18nc("@title", "What does the system need at its first start?"));
    m_firstStartPage->setIcon(QIcon::fromTheme(u"user-identity"_s));
    setAppropriate(m_firstStartPage, false);
}

bool NewVmWizard::installsLinux() const
{
    return source() == Source::Iso && m_info && m_linuxInstall->isOn();
}

bool NewVmWizard::canSetUpGuest() const
{
    if (source() != Source::Import && source() != Source::InPlace) {
        return false;
    }
    const std::optional<OsEntry> system = chosenSystem();
    const Appliance *appliance = system ? Appliances::find(system->id) : nullptr;
    return appliance == nullptr || appliance->isCloudImage;
}

bool NewVmWizard::setsUpGuest() const
{
    return canSetUpGuest() && m_firstStart->isOn();
}

void NewVmWizard::updateInstallationPage()
{
    if (m_installationPage == nullptr || m_summaryPage == nullptr) {
        return;
    }
    const bool hasSystem = canSetUpGuest();
    setAppropriate(m_firstStartPage, hasSystem);
    setValid(m_firstStartPage, !hasSystem || m_firstStart->isComplete());
    const bool isIso = source() == Source::Iso && m_info;
    const bool isWindows = isIso && m_unattended->hasEditions();
    const bool isLinux = isIso && m_linuxInstall->hasMedium();
    m_unattended->setVisible(isWindows);
    m_linuxInstall->setVisible(isLinux);
    setAppropriate(m_installationPage, isWindows || isLinux);
    setValid(m_installationPage, (!isWindows || m_unattended->isComplete()) && (!isLinux || m_linuxInstall->isComplete()));
    scheduleCheck();
}

void NewVmWizard::saveAnswers()
{
    const VmManager::CreateRequest wanted = request();
    if (!wanted.answers) {
        return;
    }
    const QString file = QFileDialog::getSaveFileName(this,
                                                      i18nc("@title:window", "Save the Answers"),
                                                      QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).filePath(u"Autounattend.xml"_s),
                                                      i18nc("@item:inlistbox file type", "Answer files (*.xml)"));
    if (file.isEmpty()) {
        return;
    }
    const AnswerFile::Machine machine{
        .uefi = wanted.options.hardware.firmware == Firmware::Uefi,
        .disk = wanted.options.hardware.disk,
        .nic = wanted.options.hardware.nic,
        .driversCd = wanted.driversIso.has_value(),
    };
    if (const Status saved = writeFileAtomic(file, AnswerFile::xml(*wanted.answers, machine, true)); !saved) {
        Messages::showError(this, saved.error());
    }
}

void NewVmWizard::buildHardwarePage()
{
    const ResourceDefaults initial;
    auto *page = new QWidget;
    auto *layout = new QVBoxLayout(page);
    auto *form = new QFormLayout;
    layout->addLayout(form);
    m_processors = new ProcessorFields(form, ProcessorFields::Detail::SocketsAndCores, this);
    m_processors->show(CpuConfig{.cores = initial.cpus});
    m_cpuModel = new DropDown(page);
    m_cpuModel->setObjectName("cpumodel"_L1);
    m_cpuModel->setToolTip(Hardware::cpuModelHint());
    form->addRow(i18nc("@label:listbox", "Processor model:"), m_cpuModel);
    connect(m_cpuModel, &QComboBox::currentIndexChanged, this, [this] {
        edited(Choice::CpuModel);
    });
    m_memory = new SizeEdit({SizeEdit::Unit::MiB, SizeEdit::Unit::GiB}, Limits::MinMemoryMiB * BytesPerMiB, Limits::MaxMemoryMiB * BytesPerMiB, page);
    m_memory->setName(i18nc("@label:spinbox", "Memory"));
    m_memory->setObjectName("memory"_L1);
    m_memory->setBytes(initial.memoryMiB * BytesPerMiB);
    form->addRow(i18nc("@label:spinbox", "Memory:"), m_memory);
    m_diskSize = new SizeEdit({SizeEdit::Unit::MiB, SizeEdit::Unit::GiB, SizeEdit::Unit::TiB}, BytesPerMiB, VmManager::MaxDiskBytes, page);
    m_diskSize->setName(i18nc("@label:spinbox", "Disk size"));
    m_diskSize->setObjectName("disksize"_L1);
    m_diskSize->setBytes(initial.diskBytes);
    form->addRow(i18nc("@label:spinbox", "Disk size:"), m_diskSize);
    m_encryption = new EncryptionEdit(false, page);
    form->addRow(QString(), m_encryption);
    connect(m_encryption, &EncryptionEdit::changed, this, &NewVmWizard::scheduleCheck);
    m_hardwareMessage = makeMessage(page, u"hardwaremessage"_s);
    layout->addWidget(m_hardwareMessage);
    layout->addStretch();
    connect(m_diskSize, &SizeEdit::bytesChanged, this, [this] {
        edited(Choice::DiskSize);
    });
    connect(m_memory, &SizeEdit::bytesChanged, this, [this] {
        edited(Choice::Memory);
    });
    connect(m_processors, &ProcessorFields::changed, this, [this] {
        edited(Choice::Cpus);
    });
    m_hardwarePage = addPage(page, i18nc("@title:tab", "Processor, Memory and Disk"));
    m_hardwarePage->setHeader(i18nc("@title", "How much of this computer may it use?"));
    m_hardwarePage->setIcon(QIcon::fromTheme(u"cpu"_s));
}

void NewVmWizard::buildDevicesPage()
{
    auto *area = new QScrollArea;
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    auto *page = new QWidget;
    area->setWidget(page);
    auto *layout = new QVBoxLayout(page);
    m_devicesForm = new QFormLayout;
    layout->addLayout(m_devicesForm);
    const auto addList = [&](const QString &objectName, const QString &label, Choice choice) {
        auto *list = new DropDown(page);
        list->setObjectName(objectName);
        m_devicesForm->addRow(label, list);
        connect(list, &QComboBox::currentIndexChanged, this, [this, choice] {
            edited(choice);
        });
        return list;
    };
    const auto addBox = [&](const QString &objectName, const QString &text, Choice choice) {
        auto *box = new QCheckBox(text, page);
        box->setObjectName(objectName);
        m_devicesForm->addRow(QString(), box);
        connect(box, &QCheckBox::toggled, this, [this, choice] {
            edited(choice);
        });
        return box;
    };
    m_driversCd = addBox(u"driverscd"_s, i18nc("@option:check", "Add a CD drive with the VirtIO drivers for Microsoft Windows"), Choice::DriversCd);
    m_driversFile = new KUrlRequester(page);
    m_driversFile->setObjectName("driversfile"_L1);
    m_driversFile->setMode(KFile::File | KFile::ExistingOnly | KFile::LocalOnly);
    m_driversFile->setNameFilters(
        {i18nc("@item:inlistbox file filter", "ISO files") + u" (*.iso *.ISO)"_s, i18nc("@item:inlistbox file filter", "All files") + u" (*)"_s});
    m_driversFile->setPlaceholderText(i18n("The virtio-win ISO file"));
    const QString remembered = wizardConfig().readPathEntry(DriversIsoKey, QString());
    if (!remembered.isEmpty() && QFileInfo(remembered).isFile()) {
        m_driversFile->setText(remembered);
    }
    connect(m_driversFile, &KUrlRequester::textChanged, this, &NewVmWizard::applyHardware);
    nameParts(m_driversFile, i18nc("@label:chooser", "CD with drivers"));
    m_devicesForm->addRow(i18nc("@label:chooser", "CD with drivers:"), m_driversFile);
    FormGroups::add(m_devicesForm, u"computer"_s, i18nc("@title:group", "Machine and Security"));
    m_chipset = addList(u"chipset"_s, i18nc("@label:listbox", "Machine type:"), Choice::Chipset);
    m_firmware = addList(u"firmware"_s, i18nc("@label:listbox", "Firmware:"), Choice::Firmware);
    m_secureBoot = addBox(u"secureboot"_s, i18nc("@option:check", "Secure Boot: starts only signed systems"), Choice::SecureBoot);
    m_secureBoot->setToolTip(Hints::secureBoot());
    m_tpm = addBox(u"tpm"_s, i18nc("@option:check", "TPM 2.0: keeps keys, for example of BitLocker"), Choice::Tpm);
    m_tpm->setToolTip(Hints::tpm());
    m_chipset->setToolTip(Hints::chipset());
    m_firmware->setToolTip(Hints::firmware());
    FormGroups::add(m_devicesForm, u"drive-harddisk"_s, i18nc("@title:group", "Disk and Network"));
    m_disk = addList(u"diskbus"_s, i18nc("@label:listbox", "Disk connection:"), Choice::Disk);
    m_nic = addList(u"nicmodel"_s, i18nc("@label:listbox", "Network card:"), Choice::Nic);
    m_network = new NetworkLinkEdit(page);
    m_network->setObjectName("network"_L1);
    connect(m_network, &NetworkLinkEdit::changed, this, &NewVmWizard::scheduleCheck);
    m_devicesForm->addRow(i18nc("@label:listbox", "Network:"), m_network);
    m_cards = new QSpinBox(page);
    m_cards->setObjectName("cards"_L1);
    m_cards->setRange(1, Limits::MaxNics);
    m_cards->setToolTip(
        i18nc("@info:tooltip", "Cards after the first are on the internal network \"internal\". Choose others in the settings, or draw them under Networks."));
    m_cards->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    connect(m_cards, &QSpinBox::valueChanged, this, [this] {
        m_cardsEdited = m_cardsEdited || !m_filling;
        scheduleCheck();
    });
    m_devicesForm->addRow(i18nc("@label:spinbox", "Number of cards:"), m_cards);
    m_disk->setToolTip(Hints::diskConnection());
    m_nic->setToolTip(Hints::nicModel());
    FormGroups::add(m_devicesForm, u"video-display"_s, i18nc("@title:group", "Screen and Sound"));
    m_video = addList(u"video"_s, i18nc("@label:listbox", "Display adapter:"), Choice::Video);
    m_video->setToolTip(Hints::displayAdapter());
    m_sound = addList(u"sound"_s, i18nc("@label:listbox", "Sound card:"), Choice::Sound);
    m_sound->setToolTip(Hints::soundCard());
    m_soundOutput = addBox(u"soundoutput"_s, i18nc("@option:check", "Play its sound on this computer"), Choice::SoundOutput);
    m_devicesMessage = makeMessage(page, u"devicesmessage"_s);
    layout->addWidget(m_devicesMessage);
    m_devicesNote = makeMessage(page, u"devicesnote"_s);
    layout->addWidget(m_devicesNote);
    layout->addStretch();
    m_devicesPage = addPage(area, i18nc("@title:tab", "Devices"));
    m_devicesPage->setHeader(i18nc("@title", "Which hardware does the system see?"));
    m_devicesPage->setIcon(QIcon::fromTheme(u"preferences-devices-tree"_s));
}

void NewVmWizard::buildSummaryPage()
{
    auto *area = new QScrollArea;
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    auto *page = new QWidget;
    area->setWidget(page);
    auto *layout = new QVBoxLayout(page);
    m_summary = new QFormLayout;
    m_summary->setObjectName("summary"_L1);
    // Breeze keeps fields at their preferred width, which is narrow for a text that can wrap.
    m_summary->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    layout->addLayout(m_summary);
    m_start = new QCheckBox(i18nc("@option:check", "Start it right away"), page);
    m_start->setObjectName("start"_L1);
    m_start->setChecked(true);
    layout->addWidget(m_start);
    m_progress = new QProgressBar(page);
    m_progress->hide();
    layout->addWidget(m_progress);
    m_createMessage = makeMessage(page, u"createmessage"_s);
    layout->addWidget(m_createMessage);
    layout->addStretch();
    m_summaryPage = addPage(area, i18nc("@title:tab", "Summary"));
    m_summaryPage->setHeader(i18nc("@title", "This will be created"));
    m_summaryPage->setIcon(QIcon::fromTheme(u"dialog-ok"_s));
}

NewVmWizard::Source NewVmWizard::source() const
{
    if (m_importButton->isChecked()) {
        return Source::Import;
    }
    if (m_inPlaceButton->isChecked()) {
        return Source::InPlace;
    }
    return m_emptyButton->isChecked() ? Source::Empty : Source::Iso;
}

void NewVmWizard::setSourceFile(const QString &file)
{
    const bool isIso = file.endsWith(".iso"_L1, Qt::CaseInsensitive);
    (isIso ? m_isoButton : m_importButton)->setChecked(true);
    m_file->setUrl(QUrl::fromLocalFile(file));
}

QString NewVmWizard::sourceFile() const
{
    // The user may type a path that starts with ~.
    const QString local = m_file->url().toLocalFile();
    return local.isEmpty() ? QString() : QDir::cleanPath(local);
}

bool NewVmWizard::isInstalled() const
{
    return source() == Source::Import || source() == Source::InPlace;
}

std::optional<DiskBus> NewVmWizard::connectionBefore() const
{
    const QVariant chosen = m_before->currentData();
    return isInstalled() && chosen.isValid() ? std::optional(static_cast<DiskBus>(chosen.toInt())) : std::nullopt;
}

void NewVmWizard::sourceChanged()
{
    if (m_summaryPage == nullptr) {
        return;
    }
    ++m_sourceGeneration;
    m_info.reset();
    m_confirmRaw->setChecked(false);
    const Source kind = source();
    m_file->setVisible(kind != Source::Empty);
    m_beforeArea->setVisible(isInstalled());
    m_file->setNameFilters(kind == Source::Iso
                               ? QStringList{i18nc("@item:inlistbox file filter", "ISO files") + u" (*.iso *.ISO *.img)"_s,
                                             i18nc("@item:inlistbox file filter", "All files") + u" (*)"_s}
                               : QStringList{i18nc("@item:inlistbox file filter", "Disk images") + u" (*.vdi *.vmdk *.vhd *.vhdx *.qcow2 *.raw *.img)"_s,
                                             i18nc("@item:inlistbox file filter", "All files") + u" (*)"_s});
    const QString file = sourceFile();
    if (kind == Source::Empty) {
        m_info = SourceInfo{};
    } else if (!file.isEmpty()) {
        runInBackground(
            this,
            [kind, file] {
                SourceInfo info;
                const QFileInfo entry(file);
                if (!entry.isFile() || !entry.isReadable()) {
                    info.error = Error{ErrorCode::NotFound, i18n("The file does not exist or cannot be read."), {}};
                } else if (kind == Source::Iso) {
                    info.system = OsList::detect(file);
                    info.is32BitWindows = OsList::is32BitWindows(file);
                    if (!info.system) {
                        info.system = OsList::find(Appliances::detect(file));
                    }
                    if (Result<LinuxMedium> medium = LinuxMedia::readIso(file)) {
                        info.linuxMedium = std::move(*medium);
                    }
                    // A version of Microsoft Windows can be newer than the list of systems.
                    if (!info.system || info.system->family == OsFamily::Windows) {
                        if (Result<QList<WindowsEdition>> editions = WindowsMedia::readIso(file)) {
                            info.editions = std::move(*editions);
                        } else if (info.system) {
                            info.editionsProblem = editions.error().message;
                        }
                    }
                } else if (Result<ImageInfo> image = DiskImport::inspect(Paths::qemuImgBinary(), file)) {
                    info.image = std::move(*image);
                } else {
                    info.error = image.error();
                }
                return info;
            },
            [this, generation = m_sourceGeneration](const SourceInfo &info) {
                if (generation == m_sourceGeneration) {
                    showSourceInfo(info);
                }
            });
    }
    // A disk with a system on it can need other hardware than an empty one. This also looks at the page of the installation.
    applyHardware();
    updateSourcePage();
    scheduleCheck();
}

void NewVmWizard::showSourceInfo(const SourceInfo &info)
{
    m_info = info;
    if (info.system) {
        m_system->setCurrentId(info.system->id);
    }
    m_unattended->setEditions(info.editions);
    m_linuxInstall->setMedium(info.linuxMedium);
    updateInstallationPage();
    // Another file can hold the same system for another processor.
    applyHardware();
    updateSourcePage();
    scheduleCheck();
}

void NewVmWizard::updateSourcePage()
{
    const Source kind = source();
    const bool unknownImage = m_info && m_info->image && m_info->image->format == u"raw"_s;
    m_confirmRaw->setVisible(unknownImage);
    bool valid = m_info.has_value() && !m_info->error;
    if (!m_info) {
        showMessage(m_sourceMessage, KMessageWidget::Information, sourceFile().isEmpty() ? i18n("Choose a file.") : i18n("Looking at the file…"));
    } else if (m_info->error) {
        showMessage(m_sourceMessage, KMessageWidget::Error, m_info->error->fullText());
    } else if (unknownImage) {
        valid = m_confirmRaw->isChecked();
        showMessage(m_sourceMessage,
                    KMessageWidget::Warning,
                    i18n("The file was not recognised as a disk image. Go on only when you know that it holds plain disk content."));
    } else if (m_info->image) {
        const QString &format = m_info->image->format;
        const bool usable = kind != Source::InPlace || format == u"qcow2"_s;
        valid = usable;
        const QString found =
            i18nc("format, size", "%1, %2", DiskImport::formatLabel(format), KFormat().formatByteSize(static_cast<double>(m_info->image->virtualSizeBytes)));
        showMessage(m_sourceMessage,
                    usable ? KMessageWidget::Positive : KMessageWidget::Error,
                    usable ? found : found + u'\n' + i18n("Only qcow2 and raw images can be used where they are. Choose to copy the image instead."));
    } else if (kind == Source::Iso) {
        showMessage(m_sourceMessage,
                    KMessageWidget::Positive,
                    m_info->system ? i18n("Recognised: %1", m_info->system->name)
                            + (m_info->editionsProblem.isEmpty() ? QString() : u'\n' + i18n("It can only be installed by hand: %1", m_info->editionsProblem))
                                   : i18n("The system on this ISO file was not recognised. Choose it on the next page."));
    } else {
        m_sourceMessage->hide();
    }
    setValid(m_sourcePage, valid);
    m_diskSize->setEnabled(kind == Source::Iso || kind == Source::Empty);
    // A file that is used where it is stays as it is.
    m_encryption->setEnabled(kind != Source::InPlace);
}

void NewVmWizard::systemChanged()
{
    if (const OsEntry *system = m_system->currentEntry(); system != nullptr) {
        const ResourceDefaults defaults = Profiles::resources(*system);
        const QScopedValueRollback filling(m_filling, true);
        if (!m_edited.contains(Choice::Memory)) {
            m_memory->setBytes(defaults.memoryMiB * BytesPerMiB);
        }
        if (!m_edited.contains(Choice::Cpus)) {
            m_processors->show(CpuConfig{.cores = defaults.cpus});
        }
        if (!m_edited.contains(Choice::DiskSize)) {
            m_diskSize->setBytes(defaults.diskBytes);
        }
        if (!m_edited.contains(Choice::DriversCd)) {
            m_driversCd->setChecked(Profiles::driverSource(*system) == Profiles::DriverSource::Cd);
        }
        if (m_name->text().isEmpty() || m_name->text() == m_proposedName) {
            m_proposedName = isValidVmName(system->name) ? system->name : system->id;
            m_name->setText(m_proposedName);
        }
    }
    applyHardware();
}

void NewVmWizard::edited(Choice choice)
{
    if (m_filling) {
        return;
    }
    m_edited.insert(choice);
    m_hardware = shownHardware();
    applyHardware();
}

HardwareProfile NewVmWizard::shownHardware() const
{
    HardwareProfile hardware = m_hardware;
    if (m_chipset->count() == 0) {
        return hardware;
    }
    hardware.cpu = chosen<CpuModel>(m_cpuModel);
    hardware.chipset = chosen<Chipset>(m_chipset);
    hardware.firmware = chosen<Firmware>(m_firmware);
    hardware.secureBoot = m_secureBoot->isChecked();
    hardware.tpm = m_tpm->isChecked();
    hardware.disk = chosen<DiskBus>(m_disk);
    hardware.nic = chosen<NicModel>(m_nic);
    hardware.video = chosen<VideoModel>(m_video);
    hardware.sound = chosen<SoundModel>(m_sound);
    hardware.soundOutput = m_soundOutput->isChecked() ? SoundOutput::PipeWire : SoundOutput::Off;
    return hardware;
}

bool NewVmWizard::offersDriversCd() const
{
    const OsEntry *system = m_system->currentEntry();
    if (system == nullptr) {
        return false;
    }
    const Profiles::DriverSource source = Profiles::driverSource(*system);
    return source == Profiles::DriverSource::Cd || source == Profiles::DriverSource::CdByChoice;
}

QString NewVmWizard::driversFile() const
{
    if (!offersDriversCd() || !m_driversCd->isChecked()) {
        return {};
    }
    const QString local = m_driversFile->url().toLocalFile();
    return local.isEmpty() ? QString() : QDir::cleanPath(local);
}

std::optional<OsEntry> NewVmWizard::chosenSystem() const
{
    const OsEntry *entry = m_system->currentEntry();
    if (entry == nullptr) {
        return std::nullopt;
    }
    OsEntry system = *entry;
    system.image32Bit = m_info && m_info->is32BitWindows;
    return system;
}

void NewVmWizard::applyHardware()
{
    if (m_devicesPage == nullptr) {
        return;
    }
    const std::optional<OsEntry> system = chosenSystem();
    HardwareProfile recommended = system ? Profiles::hardware(*system, !driversFile().isEmpty()) : Profiles::hardware(QString(), false);
    if (isInstalled()) {
        Profiles::fitToInstalledDisk(recommended, system, connectionBefore());
    }
    HardwareProfile next = recommended;
    const auto keep = [this, &next](Choice choice, auto member) {
        if (m_edited.contains(choice)) {
            next.*member = m_hardware.*member;
        }
    };
    keep(Choice::CpuModel, &HardwareProfile::cpu);
    keep(Choice::Chipset, &HardwareProfile::chipset);
    keep(Choice::Firmware, &HardwareProfile::firmware);
    keep(Choice::SecureBoot, &HardwareProfile::secureBoot);
    keep(Choice::Tpm, &HardwareProfile::tpm);
    keep(Choice::Disk, &HardwareProfile::disk);
    keep(Choice::Nic, &HardwareProfile::nic);
    keep(Choice::Video, &HardwareProfile::video);
    keep(Choice::Sound, &HardwareProfile::sound);
    keep(Choice::SoundOutput, &HardwareProfile::soundOutput);
    const HardwareProfile wanted = next;
    Hardware::fitTo(next, next.chipset);
    next.secureBoot = next.secureBoot && next.firmware == Firmware::Uefi;
    if (next.sound == SoundModel::None) {
        next.soundOutput = SoundOutput::Off;
    }

    // Shown when it differs from what the user or the system asked for (HW-5).
    m_adapted.clear();
    const auto compare = [this](const QString &what, const QString &before, const QString &after) {
        if (before != after) {
            m_adapted.append(i18nc("a kind of device, its new and its old value", "%1: %2 instead of %3", what, after, before));
        }
    };
    if (m_edited.contains(Choice::Chipset)) {
        compare(i18n("Disk connection"), Hardware::label(wanted.disk), Hardware::label(next.disk));
        compare(i18n("Network card"), Hardware::label(wanted.nic), Hardware::label(next.nic));
        compare(i18n("Sound card"), Hardware::label(wanted.sound), Hardware::label(next.sound));
        if (wanted.tpm && !next.tpm) {
            m_adapted.append(i18n("No TPM"));
        }
        if (wanted.secureBoot && !next.secureBoot && next.firmware == Firmware::Uefi) {
            m_adapted.append(i18n("No Secure Boot"));
        }
    }

    // A disk of an old Windows gets its driver from a floppy.
    if (system && Profiles::driverSource(*system) == Profiles::DriverSource::Floppy && next.chipset == Chipset::I440fx
        && (next.disk == DiskBus::VirtioScsi || next.disk == DiskBus::VirtioBlk)) {
        next.floppies = std::max(next.floppies, 1);
    }
    m_hardware = next;

    const QScopedValueRollback filling(m_filling, true);
    HardwareProfile marked = recommended;
    Hardware::fitTo(marked, next.chipset);
    fillChoices(m_cpuModel, Hardware::cpuModels(Accel::Kvm), next.cpu, std::optional(recommended.cpu));
    fillChoices(m_chipset, {Chipset::Q35, Chipset::I440fx}, next.chipset, std::optional(recommended.chipset));
    fillChoices(m_firmware, {Firmware::Bios, Firmware::Uefi}, next.firmware, std::optional(recommended.firmware));
    fillChoices(m_disk, Hardware::diskBuses(next.chipset), next.disk, std::optional(marked.disk));
    fillChoices(m_nic, Hardware::nicModels(next.chipset), next.nic, std::optional(marked.nic));
    fillChoices(m_video, Hardware::videoModels(), next.video, std::optional(marked.video));
    fillChoices(m_sound, Hardware::soundModels(next.chipset), next.sound, std::optional(marked.sound));
    DropDown::alignWidths({m_chipset, m_firmware, m_disk, m_nic, m_network->kindList(), m_video, m_sound});
    if (!m_cardsEdited) {
        const Appliance *appliance = system ? Appliances::find(system->id) : nullptr;
        m_cards->setValue(appliance != nullptr ? appliance->nics : 1);
    }
    m_secureBoot->setChecked(next.secureBoot);
    m_secureBoot->setEnabled(next.chipset == Chipset::Q35 && next.firmware == Firmware::Uefi);
    m_tpm->setChecked(next.tpm);
    m_tpm->setEnabled(next.chipset == Chipset::Q35);
    m_soundOutput->setChecked(next.soundOutput == SoundOutput::PipeWire);
    m_soundOutput->setEnabled(next.sound != SoundModel::None);
    m_devicesForm->setRowVisible(m_driversCd, offersDriversCd());
    m_devicesForm->setRowVisible(m_driversFile, offersDriversCd() && m_driversCd->isChecked());
    updateInstallationPage();
    scheduleCheck();
}

QStringList NewVmWizard::devicesNotes(bool warnings) const
{
    QStringList texts;
    const std::optional<OsEntry> system = chosenSystem();
    if (!system) {
        return texts;
    }
    const QString drivers = driversFile();
    if (!warnings && !m_adapted.isEmpty()) {
        texts.append(i18n("This machine type cannot have everything. Changed: %1.", m_adapted.join(u", "_s)));
    }
    const QList<Profiles::DriverNote> notes = Profiles::driverNotes(*system, m_hardware.disk, m_hardware.nic, !drivers.isEmpty(), isInstalled());
    for (const Profiles::DriverNote &note : notes) {
        if (note.isWarning == warnings) {
            texts.append(note.text);
        }
    }
    if (const QString note = isInstalled() ? Profiles::connectionNote(system, m_hardware.disk, connectionBefore()) : QString(); warnings && !note.isEmpty()) {
        texts.append(note);
    }
    if (const QString note = Hardware::startNote(m_hardware.disk, m_hardware.firmware); warnings && !note.isEmpty()) {
        texts.append(note);
    }
    if (!warnings && notes.isEmpty() && offersDriversCd() && m_driversCd->isChecked() && drivers.isEmpty()) {
        texts.append(
            i18n("Without an ISO file with drivers, Microsoft Windows uses its own drivers for a SATA disk and an Intel network card. That works, but is "
                 "slower than VirtIO."));
    }
    return texts;
}

VmManager::CreateRequest NewVmWizard::request() const
{
    using VmManager::DiskSource;
    VmManager::CreateRequest request;
    request.options.name = m_name->text().trimmed();
    request.options.os = m_system->currentId();
    CpuConfig cpu;
    m_processors->apply(cpu);
    request.options.sockets = cpu.sockets;
    request.options.cores = cpu.cores;
    request.options.memoryMiB = m_memory->bytes() / BytesPerMiB;
    const QString location = m_location->url().toLocalFile();
    request.location = location.isEmpty() ? QString() : QDir::cleanPath(location);
    request.nicLink = m_network->link();
    request.extraNics = m_cards->value() - 1;
    request.options.hardware = m_hardware;
    if (const QString drivers = driversFile(); !drivers.isEmpty()) {
        request.driversIso = drivers;
    }
    DiskSource disk;
    const Source kind = source();
    if (kind == Source::Iso || kind == Source::Empty) {
        disk.sizeBytes = m_diskSize->bytes();
        request.iso = kind == Source::Iso ? sourceFile() : QString();
    } else {
        disk.kind = kind == Source::Import ? DiskSource::Kind::Import : DiskSource::Kind::UseInPlace;
        disk.file = sourceFile();
        disk.format = m_info && m_info->image ? m_info->image->format : QString();
    }
    disk.encrypt = m_encryption->isOn();
    request.disk = disk;
    if (kind == Source::Iso && m_info && m_unattended->hasEditions()) {
        request.answers = m_unattended->answers();
    }
    if (installsLinux()) {
        // The password comes in accept(), because its hash takes a moment to make and this is called for each change.
        request.linuxAnswers = m_linuxInstall->fields();
    }
    return request;
}

void NewVmWizard::scheduleCheck()
{
    // Until the answer is there the page cannot be left.
    ++m_checkGeneration;
    if (m_systemPage != nullptr) {
        setValid(m_systemPage, false);
    }
    if (m_hardwarePage != nullptr) {
        setValid(m_hardwarePage, false);
    }
    if (m_devicesPage != nullptr) {
        setValid(m_devicesPage, false);
    }
    m_checkTimer.start();
}

void NewVmWizard::check()
{
    const VmManager::CreateRequest wanted = request();
    if (wanted.options.os.isEmpty()) {
        showMessage(m_nameMessage,
                    KMessageWidget::Information,
                    m_system->isEnabled() ? i18n("Choose a system from the list, or \"Other system\".") : i18n("Loading the list of systems…"));
        return;
    }
    runInBackground(
        this,
        [wanted] {
            Verdict verdict;
            const Result<Inventory> inventory = Inventory::load();
            if (!inventory) {
                verdict.nameError = inventory.error().fullText();
                return verdict;
            }
            VmManager::CreateRequest nameOnly = wanted;
            nameOnly.iso.reset();
            nameOnly.answers.reset();
            nameOnly.disk.reset();
            nameOnly.driversIso.reset();
            nameOnly.options.hardware = {};
            nameOnly.nicLink = {};
            if (const Status named = VmManager::checkRequest(nameOnly, *inventory); !named) {
                verdict.nameError = named.error().fullText();
                return verdict;
            }
            if (const Status all = VmManager::checkRequest(wanted, *inventory); !all) {
                verdict.devicesError = all.error().fullText();
            }
            if (wanted.options.hardware.tpm) {
                if (const CheckResult swtpm = HostCheck::checkSwtpm(); swtpm.level != CheckLevel::Ok) {
                    verdict.devicesWarnings.append(swtpm.message + u' ' + swtpm.fix);
                }
            }
            if (wanted.options.hardware.soundOutput == SoundOutput::PipeWire && !HostCheck::canPlaySound()) {
                verdict.devicesWarnings.append(HostCheck::checkPipeWire().message);
            }
            const std::optional<qint64> space = DiskImport::freeSpace(VmManager::targetFolder(wanted, *inventory));
            if (space && wanted.disk && wanted.disk->kind == VmManager::DiskSource::Kind::New && wanted.disk->sizeBytes > *space) {
                verdict.hardwareWarning = i18n("Only %1 is free. The disk grows as the guest uses it; when the space runs out, the guest stops.",
                                               KFormat().formatByteSize(static_cast<double>(*space)));
            }
            return verdict;
        },
        [this, generation = m_checkGeneration](const Verdict &verdict) {
            if (generation != m_checkGeneration) {
                return;
            }
            showMessage(m_nameMessage, KMessageWidget::Error, verdict.nameError);
            showMessage(m_hardwareMessage, KMessageWidget::Warning, verdict.hardwareWarning);
            const bool impossible = !verdict.devicesError.isEmpty();
            showMessage(m_devicesMessage,
                        impossible ? KMessageWidget::Error : KMessageWidget::Warning,
                        impossible ? verdict.devicesError : (devicesNotes(true) + verdict.devicesWarnings).join(u"\n\n"_s));
            showMessage(m_devicesNote, KMessageWidget::Information, devicesNotes(false).join(u"\n\n"_s));
            const bool named = verdict.nameError.isEmpty();
            setValid(m_systemPage, named);
            setValid(m_hardwarePage, named && m_encryption->isComplete());
            setValid(m_devicesPage, named && !impossible);
        });
}

void NewVmWizard::updateSummary()
{
    const VmManager::CreateRequest wanted = request();
    const KFormat format;
    const OsEntry *system = m_system->currentEntry();
    const VmManager::DiskSource disk = wanted.disk.value_or(VmManager::DiskSource());
    while (m_summary->rowCount() > 0) {
        m_summary->removeRow(0);
    }
    const auto add = [this](const QString &label, const QString &text) {
        auto *value = new QLabel;
        value->setTextFormat(Qt::PlainText);
        value->setText(text);
        value->setWordWrap(true);
        m_summary->addRow(label, value);
    };
    add(i18nc("@label", "Name:"), wanted.options.name);
    add(i18nc("@label", "System:"), system != nullptr ? system->name : m_system->currentId());
    add(i18nc("@label", "Folder:"), QDir(wanted.location).filePath(wanted.options.name));
    add(i18nc("@label", "Processors:"), Hardware::processors(CpuConfig{.sockets = wanted.options.sockets, .cores = wanted.options.cores}));
    add(i18nc("@label", "Memory:"), format.formatByteSize(static_cast<double>(wanted.options.memoryMiB * BytesPerMiB)));
    add(i18nc("@label", "Processor model:"), Hardware::label(wanted.options.hardware.cpu));
    switch (source()) {
    case Source::Iso:
        add(i18nc("@label", "New disk:"), format.formatByteSize(static_cast<double>(disk.sizeBytes)));
        add(i18nc("@label", "CD:"), wanted.iso.value_or(QString()));
        break;
    case Source::Empty:
        add(i18nc("@label", "New disk:"), format.formatByteSize(static_cast<double>(disk.sizeBytes)));
        add(i18nc("@label", "CD:"), i18n("Empty drive"));
        break;
    case Source::Import:
        add(i18nc("@label", "Disk:"), i18n("A copy of %1", disk.file));
        break;
    case Source::InPlace:
        add(i18nc("@label", "Disk:"), i18n("%1, used where it is", disk.file));
        break;
    }
    if (wanted.answers) {
        add(i18nc("@label", "Installation:"), i18n("%1 installs itself, with the account %2", wanted.answers->edition.displayName, wanted.answers->userName));
    }
    if (wanted.linuxAnswers) {
        add(i18nc("@label", "Installation:"), i18n("%1 installs itself, with the account %2", wanted.linuxAnswers->medium.name, wanted.linuxAnswers->userName));
    }
    if (setsUpGuest()) {
        add(i18nc("@label", "First start:"), i18n("The guest sets itself up, when it has cloud-init"));
    }
    if (disk.encrypt) {
        add(i18nc("@label", "Encryption:"), i18n("With a password, which is asked at each start"));
    }
    add(i18nc("@label", "Network:"),
        wanted.extraNics == 0 ? connectionText(m_network->link())
                              : i18np("%2, and one more card on the internal network",
                                      "%2, and %1 more cards on the internal network",
                                      wanted.extraNics,
                                      connectionText(m_network->link())));
    const HardwareProfile &hardware = wanted.options.hardware;
    QStringList firmware{Hardware::label(hardware.firmware)};
    if (hardware.secureBoot) {
        firmware.append(i18n("Secure Boot"));
    }
    if (hardware.tpm) {
        firmware.append(i18n("TPM 2.0"));
    }
    if (wanted.driversIso) {
        add(i18nc("@label", "CD with drivers:"), *wanted.driversIso);
    }
    add(i18nc("@label", "Machine type:"), Hardware::label(hardware.chipset));
    add(i18nc("@label", "Firmware:"), firmware.join(u", "_s));
    add(i18nc("@label", "Disk connection:"), Hardware::label(hardware.disk));
    add(i18nc("@label", "Network card:"), Hardware::label(hardware.nic));
    add(i18nc("@label", "Display adapter:"), Hardware::label(hardware.video));
    add(i18nc("@label", "Sound card:"), Hardware::label(hardware.sound));
    m_createMessage->hide();
}

void NewVmWizard::setCreating(bool creating)
{
    m_creating = creating;
    m_progress->setVisible(creating);
    m_start->setEnabled(!creating);
    // Switches the Finish button.
    setValid(m_summaryPage, !creating);
}

void NewVmWizard::accept()
{
    if (m_creating) {
        return;
    }
    VmManager::CreateRequest wanted = request();
    if (setsUpGuest()) {
        // Not in request(), which is called for each change: the hash of a password takes a moment.
        Result<FirstStartData> entered = m_firstStart->data();
        if (!entered) {
            Messages::showError(this, entered.error());
            return;
        }
        wanted.firstStart = std::move(*entered);
    }
    if (installsLinux()) {
        Result<LinuxAnswers> answers = m_linuxInstall->answers();
        if (!answers) {
            Messages::showError(this, answers.error());
            return;
        }
        wanted.linuxAnswers = std::move(*answers);
    }
    m_createMessage->hide();
    // Only a copy reports how far it is.
    m_progress->setRange(0, source() == Source::Import ? 100 : 0);
    m_progress->setValue(0);
    setCreating(true);
    m_task = std::make_unique<TaskHandle>();
    connect(m_task.get(), &TaskHandle::progressed, m_progress, &QProgressBar::setValue);
    runInBackground(
        this,
        [wanted, password = m_encryption->password(), control = m_task->control()] {
            const DiskKey::Scope key(password);
            return VmManager::create(wanted, control);
        },
        [this](const Result<QString> &folder) {
            const bool cancelled = m_task->isCancelled();
            m_task.reset();
            setCreating(false);
            if (folder) {
                if (const QString drivers = driversFile(); !drivers.isEmpty()) {
                    KConfigGroup config = wizardConfig();
                    config.writePathEntry(DriversIsoKey, drivers);
                    config.sync();
                }
                Q_EMIT created(*folder, m_start->isChecked());
                KAssistantDialog::accept();
            } else if (cancelled) {
                KAssistantDialog::reject();
            } else {
                showMessage(m_createMessage, KMessageWidget::Error, folder.error().fullText());
            }
        });
}

void NewVmWizard::back()
{
    if (!m_creating) {
        KAssistantDialog::back();
    }
}

void NewVmWizard::reject()
{
    if (m_creating) {
        // The dialog closes when the work has stopped and cleaned up after itself (WIZ-4).
        m_task->cancel();
        m_progress->setRange(0, 0);
        return;
    }
    KAssistantDialog::reject();
}

} // namespace PlasmaVm
