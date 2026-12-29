// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "host/qemuprobe.h"
#include "lifecycle/vmmonitor.h"
#include "manage/vmmanager.h"
#include "osinfo/oslist.h"

#include <KMessageWidget>
#include <KPageDialog>

#include <QStringList>

#include <memory>
#include <optional>

class QAction;
class QCheckBox;
class QComboBox;
class QLabel;
class QGroupBox;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QSpinBox;
class QTreeWidget;
class QTreeWidgetItem;

namespace PlasmaVm
{

class AdvancedPage;
class LinksPage;
class DiskOptionsEdit;
class NetworkLinkEdit;
class OsSelector;
class ProcessorFields;
class SerialPortsEdit;
class SharedFoldersEdit;
class SizeEdit;
class TaskHandle;
class CardsEdit;
class UsbDevicesEdit;

/// Changes the settings of one VM (SET-1).
///
/// The dialog works on a copy of the configuration. Images that were made for new disks are
/// removed again when the dialog is cancelled.
class SettingsDialog : public KPageDialog
{
    Q_OBJECT

public:
    /// @p takenMacs are the MAC addresses of all known VMs.
    SettingsDialog(KnownVm vm, bool running, QSet<QString> takenMacs, QWidget *parent = nullptr);
    ~SettingsDialog() override;

    /// The configuration with everything entered so far.
    [[nodiscard]] VmConfig config() const;
    /// The numbers of the vsock channels of the other VMs, so that this one gets its own.
    void setTakenVsockNumbers(const QSet<qint64> &numbers);

    /// Adds a disk; what the menu of the disk page does after a file was chosen.
    void addDisk(const VmManager::DiskSource &source, bool readOnly = false);
    /// Goes to the page with the drives and asks how to add this image: as it is, or a copy (DOL-5).
    void offerImage(const QString &file);
    /// Goes to the page with the folders and adds this one. Nothing is shared before the settings are saved (DOL-7).
    void offerFolder(const QString &path);

Q_SIGNALS:
    void saved();

public:
    void accept() override;
    void reject() override;

private:
    void buildGeneralPage();
    void buildResourcesPage();
    void buildMachinePage();
    void buildStoragePage();
    void buildBootPage();
    void buildNetworkPage();
    void buildScreenPage();
    void buildSerialPage();
    void buildUsbPage();
    void buildCardsPage();
    void fillRenderers(const QString &chosen);
    void buildFoldersPage();
    void buildStartPage();
    void buildLinksPage();
    void buildAdvancedPage();

    void load(const VmConfig &config);
    void showMachine();
    void showDrives();
    void showBootOrder();
    void showNetwork();
    void updateButtons();
    void updateHardwareWarning();

    void askNewDisk();
    /// Asks for a new size and makes the chosen disk larger, at once.
    void askGrow();
    void growDisk(const DiskConfig &disk, qint64 sizeBytes);
    void askImport();
    void askInPlace();
    void askPhysical();
    void addFolder(const QString &path);
    void askWritable(DiskConfig disk);
    void askConfirmRaw(const VmManager::DiskSource &source);
    /// Whether a copy is to be encrypted, then adds it.
    void askEncryption(const VmManager::DiskSource &source);
    /// Asks for another password for all encrypted disks, and sets it at once.
    void askNewPassword();
    void changePassword(const QString &password);
    [[nodiscard]] bool hasEncryptedDisk() const;
    void addCdrom();
    void addFloppy();
    void askMedium();
    void changeMedium(const QString &file);
    void changeChipset();
    void askResetUefi();
    void removeDrive();
    void moveBoot(int offset);
    void readBootOrder();
    void moveNic(int offset);
    void addForward();
    void removeNetworkItem();

    /// Asks before the TPM is taken away, then saves.
    void askAndSave();
    void save();
    void reload();
    void discardNewImages();
    void setBusy(bool busy);
    void showProblem(const QString &text);
    void showDone(const QString &text);
    void showMessage(KMessageWidget::MessageType type, const QString &text);

    KnownVm m_vm;
    bool m_running;
    KPageWidgetItem *m_drivesPage = nullptr;
    KPageWidgetItem *m_foldersPage = nullptr;
    QSet<QString> m_takenMacs;
    /// The configuration as it was read, and as changed by the lists.
    VmConfig m_original;
    VmConfig m_config;
    /// The devices from before and after the chipset was changed here, so that changing back
    /// gives every device its old place again.
    std::optional<VmConfig> m_beforeChipset;
    VmConfig m_afterChipset;
    std::optional<QemuInfo> m_qemu;
    /// The settings of UEFI go back to those of a new VM when the dialog saves (FW-5).
    bool m_resetUefi = false;
    /// Images made by this dialog that no saved configuration mentions yet.
    QStringList m_newImages;
    /// For the first encrypted disks of the VM, when they were made here. Nothing else knows it yet.
    QString m_diskPassword;
    std::unique_ptr<TaskHandle> m_task;

    KMessageWidget *m_message = nullptr;
    KMessageWidget *m_hardwareWarning = nullptr;
    OsSelector *m_system = nullptr;
    QPlainTextEdit *m_description = nullptr;
    SizeEdit *m_memory = nullptr;
    QCheckBox *m_balloon = nullptr;
    QCheckBox *m_growing = nullptr;
    SizeEdit *m_maximum = nullptr;
    ProcessorFields *m_processors = nullptr;
    QComboBox *m_cpuModel = nullptr;
    QCheckBox *m_hyperv = nullptr;
    QComboBox *m_chipset = nullptr;
    QComboBox *m_machine = nullptr;
    QComboBox *m_firmware = nullptr;
    QCheckBox *m_secureBoot = nullptr;
    QPushButton *m_reset = nullptr;
    QCheckBox *m_tpm = nullptr;
    QCheckBox *m_rng = nullptr;
    QComboBox *m_clock = nullptr;
    QTreeWidget *m_drives = nullptr;
    QPushButton *m_addDrive = nullptr;
    QPushButton *m_removeDrive = nullptr;
    QPushButton *m_grow = nullptr;
    QAction *m_addFloppy = nullptr;
    QPushButton *m_connection = nullptr;
    QPushButton *m_changePassword = nullptr;
    QPushButton *m_insert = nullptr;
    QPushButton *m_eject = nullptr;
    QCheckBox *m_writeProtected = nullptr;
    DiskOptionsEdit *m_diskOptions = nullptr;
    QListWidget *m_boot = nullptr;
    QPushButton *m_bootUp = nullptr;
    QPushButton *m_bootDown = nullptr;
    QTreeWidget *m_network = nullptr;
    QPushButton *m_nicUp = nullptr;
    QPushButton *m_nicDown = nullptr;
    QGroupBox *m_nicBox = nullptr;
    NetworkLinkEdit *m_nicLink = nullptr;
    QCheckBox *m_cable = nullptr;
    QCheckBox *m_vhost = nullptr;
    QLineEdit *m_mac = nullptr;
    QSpinBox *m_mtu = nullptr;
    QPushButton *m_nicModel = nullptr;
    QPushButton *m_addForward = nullptr;
    QPushButton *m_removeNetwork = nullptr;
    QSpinBox *m_screens = nullptr;
    QCheckBox *m_acceleration = nullptr;
    QComboBox *m_renderer = nullptr;
    QComboBox *m_video = nullptr;
    QComboBox *m_sound = nullptr;
    QCheckBox *m_soundOutput = nullptr;
    QCheckBox *m_microphone = nullptr;
    QCheckBox *m_spiceAgent = nullptr;
    QCheckBox *m_qemuAgent = nullptr;
    SerialPortsEdit *m_serials = nullptr;
    QCheckBox *m_parallelPort = nullptr;
    UsbDevicesEdit *m_usbDevices = nullptr;
    CardsEdit *m_cards = nullptr;
    SharedFoldersEdit *m_folders = nullptr;
    QCheckBox *m_tablet = nullptr;
    QComboBox *m_usb = nullptr;
    LinksPage *m_links = nullptr;
    AdvancedPage *m_advanced = nullptr;
    QCheckBox *m_autostart = nullptr;
    QSpinBox *m_shutdownTimeout = nullptr;
    QSpinBox *m_startOrder = nullptr;
    QSpinBox *m_startDelay = nullptr;
    QCheckBox *m_protected = nullptr;
    QCheckBox *m_pauseAtSleep = nullptr;
    QComboBox *m_autoSnapshots = nullptr;
    QSpinBox *m_keepSnapshots = nullptr;
};

} // namespace PlasmaVm
