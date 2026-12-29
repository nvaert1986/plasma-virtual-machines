// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "host/processor.h"
#include "host/qemuprobe.h"

#include <QList>
#include <QScrollArea>
#include <QUuid>

#include <optional>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPlainTextEdit;

namespace PlasmaVm
{

/// The options that few virtual machines need (ADV-1).
class AdvancedPage : public QScrollArea
{
    Q_OBJECT

public:
    explicit AdvancedPage(QWidget *parent = nullptr);

    void show(const VmConfig &config);
    /// After another chipset was chosen, which has another choice of devices.
    void showMachine(const MachineConfig &machine);
    /// The functions of Hyper-V one by one need the usual ones, which are on another page.
    void setHyperv(bool enabled);
    /// What the installed QEMU knows, to check the names of functions.
    void setQemu(const QemuInfo &qemu);

    void apply(VmConfig &config) const;
    /// What is wrong with the text that was typed, or nothing.
    [[nodiscard]] QString problem() const;

Q_SIGNALS:
    /// The user changed something.
    void changed();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void addProcessorFunctions(QFormLayout *form);
    void addHypervFunctions(QFormLayout *form);
    void showHypervFunctions();
    void addHostShare(QFormLayout *form);
    void addDevices(QFormLayout *form);
    void addIdentity(QFormLayout *form);
    void addArguments(QFormLayout *form);
    [[nodiscard]] QList<CpuFeature> features() const;
    void showNotes();

    QList<Processor::KnownFunction> m_known;
    QStringList m_qemuNames;
    Accel m_accel = Accel::Kvm;
    QUuid m_generation;

    /// One for each known function.
    QList<QComboBox *> m_functions;
    QLineEdit *m_otherFunctions = nullptr;
    QLabel *m_functionNote = nullptr;
    QCheckBox *m_limited = nullptr;
    QDoubleSpinBox *m_limit = nullptr;
    QLineEdit *m_hostCpus = nullptr;
    QLabel *m_cpuNote = nullptr;
    QComboBox *m_iommu = nullptr;
    QComboBox *m_watchdog = nullptr;
    QCheckBox *m_generationId = nullptr;
    /// One for each of smbiosFields().
    QList<QLineEdit *> m_smbios;
    QPlainTextEdit *m_smbiosTexts = nullptr;
    /// One for each of Hardware::hypervFunctions().
    QList<QCheckBox *> m_hypervFunctions;
    QStringList m_hypervPresent;
    bool m_hyperv = false;
    QPlainTextEdit *m_extraArgs = nullptr;
};

} // namespace PlasmaVm
