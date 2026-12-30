// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/hardware.h"
#include "manage/vmmanager.h"
#include "osinfo/oslist.h"
#include "qemu/qemuimg.h"
#include "unattended/linuxmedia.h"
#include "unattended/windowsmedia.h"
#include "util/result.h"

#include <KAssistantDialog>

#include <QSet>
#include <QTimer>

#include <memory>
#include <optional>

class KMessageWidget;
class KUrlRequester;
class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QProgressBar;
class QRadioButton;
class QSpinBox;

namespace PlasmaVm
{

class NetworkLinkEdit;
class OsSelector;
class ProcessorFields;
class EncryptionEdit;
class SizeEdit;
class FirstStartEdit;
class LinuxInstallEdit;
class UnattendedEdit;
class TaskHandle;

/// Creates a virtual machine in five steps (WIZ-1, WIZ-7). Nothing exists before the last one.
class NewVmWizard : public KAssistantDialog
{
    Q_OBJECT

public:
    explicit NewVmWizard(QWidget *parent = nullptr);
    ~NewVmWizard() override;

    /// Fills in the first page: an ISO file to install from, or else a disk image to copy. The user can change both.
    void setSourceFile(const QString &file);

    /// What the present choices would create.
    [[nodiscard]] VmManager::CreateRequest request() const;

Q_SIGNALS:
    /// @p start tells whether the user wants the new VM started.
    void created(const QString &folder, bool start);

public:
    void accept() override;
    void reject() override;
    void back() override;

private:
    enum class Source {
        Iso,
        Import,
        InPlace,
        Empty
    };

    /// What was found out about the chosen file.
    struct SourceInfo {
        std::optional<Error> error;
        std::optional<ImageInfo> image;
        std::optional<OsEntry> system;
        bool is32BitWindows = false;
        /// Of an ISO file with Microsoft Windows (UNA-2).
        QList<WindowsEdition> editions;
        std::optional<LinuxMedium> linuxMedium = {};
        QString editionsProblem;
    };

    /// The outcome of checking all choices, for each page.
    struct Verdict {
        QString nameError;
        QString hardwareWarning;
        QString devicesError;
        QStringList devicesWarnings;
    };

    /// What the user can choose himself, after which a system no longer decides it (WIZ-8).
    enum class Choice {
        Memory,
        Cpus,
        DiskSize,
        DriversCd,
        CpuModel,
        Chipset,
        Firmware,
        SecureBoot,
        Tpm,
        Disk,
        Nic,
        Video,
        Sound,
        SoundOutput
    };

    void buildSourcePage();
    void buildConnectionBefore(QWidget *page);
    void buildSystemPage();
    void buildInstallationPage();
    void buildHardwarePage();
    void buildDevicesPage();
    void buildSummaryPage();

    [[nodiscard]] Source source() const;
    [[nodiscard]] QString sourceFile() const;
    /// The disk image has a system already.
    [[nodiscard]] bool isInstalled() const;
    /// The connection that the disk had in the other program. Nothing when the user does not know.
    [[nodiscard]] std::optional<DiskBus> connectionBefore() const;
    void sourceChanged();
    void showSourceInfo(const SourceInfo &info);
    void updateSourcePage();
    void systemChanged();
    /// A choice was made by the user.
    void edited(Choice choice);
    /// The hardware as the lists show it.
    [[nodiscard]] HardwareProfile shownHardware() const;
    /// Shows the page about the installation only when the ISO file can do it (UNA-1).
    void updateInstallationPage();
    void buildFirstStartPage();
    /// The disk image has a system that can have cloud-init.
    [[nodiscard]] bool canSetUpGuest() const;
    [[nodiscard]] bool setsUpGuest() const;
    [[nodiscard]] bool installsLinux() const;
    void saveAnswers();
    /// Works out the hardware from the system and the choices of the user, and shows it.
    void applyHardware();
    /// The chosen system, with what is known about the ISO file.
    [[nodiscard]] std::optional<OsEntry> chosenSystem() const;
    [[nodiscard]] bool offersDriversCd() const;
    /// The CD with drivers that will be added. Empty: none.
    [[nodiscard]] QString driversFile() const;
    [[nodiscard]] QStringList devicesNotes(bool warnings) const;
    void scheduleCheck();
    void check();
    void updateSummary();
    void setCreating(bool creating);

    KPageWidgetItem *m_sourcePage = nullptr;
    KPageWidgetItem *m_systemPage = nullptr;
    KPageWidgetItem *m_installationPage = nullptr;
    KPageWidgetItem *m_hardwarePage = nullptr;
    KPageWidgetItem *m_devicesPage = nullptr;
    KPageWidgetItem *m_summaryPage = nullptr;

    QRadioButton *m_isoButton = nullptr;
    QRadioButton *m_importButton = nullptr;
    QRadioButton *m_inPlaceButton = nullptr;
    QRadioButton *m_emptyButton = nullptr;
    KUrlRequester *m_file = nullptr;
    QCheckBox *m_confirmRaw = nullptr;
    KMessageWidget *m_sourceMessage = nullptr;
    QWidget *m_beforeArea = nullptr;
    QComboBox *m_before = nullptr;

    OsSelector *m_system = nullptr;
    QLineEdit *m_name = nullptr;
    KUrlRequester *m_location = nullptr;
    KMessageWidget *m_nameMessage = nullptr;

    UnattendedEdit *m_unattended = nullptr;
    LinuxInstallEdit *m_linuxInstall = nullptr;
    QSpinBox *m_cards = nullptr;
    bool m_cardsEdited = false;
    FirstStartEdit *m_firstStart = nullptr;
    KPageWidgetItem *m_firstStartPage = nullptr;

    SizeEdit *m_memory = nullptr;
    ProcessorFields *m_processors = nullptr;
    SizeEdit *m_diskSize = nullptr;
    EncryptionEdit *m_encryption = nullptr;
    KMessageWidget *m_hardwareMessage = nullptr;

    QFormLayout *m_devicesForm = nullptr;
    QCheckBox *m_driversCd = nullptr;
    KUrlRequester *m_driversFile = nullptr;
    QComboBox *m_chipset = nullptr;
    QComboBox *m_firmware = nullptr;
    QCheckBox *m_secureBoot = nullptr;
    QCheckBox *m_tpm = nullptr;
    QComboBox *m_disk = nullptr;
    QComboBox *m_nic = nullptr;
    NetworkLinkEdit *m_network = nullptr;
    QComboBox *m_video = nullptr;
    QComboBox *m_sound = nullptr;
    QCheckBox *m_soundOutput = nullptr;
    KMessageWidget *m_devicesMessage = nullptr;
    KMessageWidget *m_devicesNote = nullptr;

    QFormLayout *m_summary = nullptr;
    QComboBox *m_cpuModel = nullptr;
    QCheckBox *m_start = nullptr;
    QProgressBar *m_progress = nullptr;
    KMessageWidget *m_createMessage = nullptr;

    QTimer m_checkTimer;
    std::optional<SourceInfo> m_info;
    HardwareProfile m_hardware;
    QSet<Choice> m_edited;
    /// The lists are being filled, so what changes in them is not a choice of the user.
    bool m_filling = false;
    /// What changed because the machine type cannot have it (HW-5).
    QStringList m_adapted;
    /// Counts the choices, so that a late answer about an earlier one is dropped.
    int m_sourceGeneration = 0;
    int m_checkGeneration = 0;
    /// The name was proposed by the wizard, so it may be replaced by a better proposal.
    QString m_proposedName;
    QString m_defaultLocation;
    std::unique_ptr<TaskHandle> m_task;
    bool m_creating = false;
};

} // namespace PlasmaVm
