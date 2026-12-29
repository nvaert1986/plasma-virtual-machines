// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "manage/vmcopy.h"

#include <QDialog>

class KUrlRequester;
class QCheckBox;
class QFormLayout;
class QLineEdit;
class QPushButton;
class QRadioButton;

namespace PlasmaVm
{

class NetworkLinkEdit;
class ProcessorFields;
class SizeEdit;
class WrappedLabel;

/// Asks for the name and the kind of a clone, and tells what it gets (COPY-1 to COPY-5). For a template it asks for
/// a new VM, with what can differ from the template (TPL-2).
class CloneDialog : public QDialog
{
    Q_OBJECT

public:
    /// @p taken are the names of the present VMs.
    CloneDialog(const KnownVm &vm, const VmCopy::ClonePreview &preview, const QStringList &taken, QWidget *parent = nullptr);

    [[nodiscard]] VmCopy::CloneRequest request() const;

private:
    void check();
    void addKinds(QFormLayout *form, const VmCopy::ClonePreview &preview);
    void addWishes(QFormLayout *form, const VmCopy::ClonePreview &preview);
    WrappedLabel *addNote(QFormLayout *form, const QString &text);

    VmConfig m_original;

    QStringList m_taken;
    QLineEdit *m_name;
    KUrlRequester *m_location;
    QRadioButton *m_full;
    QRadioButton *m_linked;
    /// Only for a template.
    ProcessorFields *m_processors = nullptr;
    SizeEdit *m_memory = nullptr;
    NetworkLinkEdit *m_network = nullptr;
    QCheckBox *m_complete = nullptr;
    WrappedLabel *m_problem;
    QPushButton *m_ok = nullptr;
};

} // namespace PlasmaVm
