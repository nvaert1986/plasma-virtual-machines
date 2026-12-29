// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "config/vmconfig.h"
#include "util/result.h"

#include <QList>
#include <QScrollArea>
#include <QSet>

class KUrlRequester;
class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;

namespace PlasmaVm
{

/// The ways out of a virtual machine that are only there when the user asks for them: another viewer, vsock,
/// shared memory and a smartcard reader. Each says what it opens.
class LinksPage : public QScrollArea
{
    Q_OBJECT

public:
    explicit LinksPage(QWidget *parent = nullptr);

    void show(const VmConfig &config);
    /// The numbers of the vsock channels of the other VMs.
    void setTakenNumbers(const QSet<qint64> &numbers);

    /// Puts the choices into @p config, or says why they do not fit.
    [[nodiscard]] Status apply(VmConfig &config) const;

private:
    void addViewer(QFormLayout *form);
    void addVsock(QFormLayout *form);
    void addMemoryBlock(QFormLayout *form);
    void addSmartcard(QFormLayout *form);
    void showNumber();
    void showCard();
    /// The number that the VM has or gets.
    [[nodiscard]] qint64 number() const;

    QSet<qint64> m_taken;
    qint64 m_number = 0;

    QCheckBox *m_spice = nullptr;
    QCheckBox *m_vsock = nullptr;
    QLabel *m_vsockNote = nullptr;
    QLineEdit *m_blockName = nullptr;
    QComboBox *m_blockSize = nullptr;
    QComboBox *m_card = nullptr;
    QFormLayout *m_form = nullptr;
    KUrlRequester *m_folder = nullptr;
    /// For logging in, signing and encryption.
    QList<QLineEdit *> m_certificates;
};

} // namespace PlasmaVm
