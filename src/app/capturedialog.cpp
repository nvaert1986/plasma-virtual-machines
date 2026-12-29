// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "capturedialog.h"

#include "lifecycle/capture.h"
#include "sizeedit.h"
#include "wrappedlabel.h"

#include <KLocalizedString>

#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPushButton>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr qint64 LargestBytes = 1024LL * 1024 * 1024 * 1024;

} // namespace

CaptureDialog::CaptureDialog(const QString &nic, const QString &file, QWidget *parent)
    : QDialog(parent)
    , m_file(new QLineEdit(file, this))
    , m_size(new SizeEdit({SizeEdit::Unit::MiB, SizeEdit::Unit::GiB}, Capture::MinBytes, LargestBytes, this))
{
    setWindowTitle(i18nc("@title:window %1 is a network card", "Capture the Traffic of %1", nic));
    auto *layout = new QVBoxLayout(this);
    auto *note = new WrappedLabel(i18n("All traffic of the network card goes to a file that Wireshark reads. It can hold passwords and other things that the guest sends without encryption."), this);
    note->setMinimumWidth(fontMetrics().averageCharWidth() * 60);
    layout->addWidget(note);
    auto *form = new QFormLayout;
    layout->addLayout(form);
    auto *row = new QWidget(this);
    auto *rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    m_file->setObjectName("capturefile"_L1);
    m_file->setAccessibleName(i18nc("@label:textbox", "File"));
    m_file->setMinimumWidth(fontMetrics().averageCharWidth() * 50);
    auto *choose = new QPushButton(QIcon::fromTheme(u"document-save-as"_s), i18nc("@action:button", "Choose…"), row);
    rowLayout->addWidget(m_file, 1);
    rowLayout->addWidget(choose);
    form->addRow(i18nc("@label:textbox", "File:"), row);
    m_size->setObjectName("capturesize"_L1);
    m_size->setName(i18nc("@label:spinbox", "Largest size"));
    m_size->setBytes(Capture::DefaultBytes);
    form->addRow(i18nc("@label:spinbox", "Largest size:"), m_size);
    layout->addStretch();

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    QPushButton *start = buttons->button(QDialogButtonBox::Ok);
    start->setText(i18nc("@action:button", "Start Capture"));
    start->setIcon(QIcon::fromTheme(u"media-record"_s));
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(choose, &QPushButton::clicked, this, &CaptureDialog::chooseFile);
    connect(m_file, &QLineEdit::textChanged, this, [this, start] {
        start->setEnabled(QDir::isAbsolutePath(CaptureDialog::file()));
    });
}

QString CaptureDialog::file() const
{
    return m_file->text().trimmed();
}

qint64 CaptureDialog::maxBytes() const
{
    return m_size->bytes();
}

void CaptureDialog::chooseFile()
{
    // The proposed folder is made only when a capture starts.
    QString start = file();
    if (!QFileInfo(QFileInfo(start).path()).isDir()) {
        start = QDir(QFileInfo(QFileInfo(start).path()).path()).filePath(QFileInfo(start).fileName());
    }
    // An existing file is refused later, so there is nothing to confirm here.
    const QString chosen = QFileDialog::getSaveFileName(this,
                                                        i18nc("@title:window", "File for the Traffic"),
                                                        start,
                                                        i18nc("@item:inlistbox file type", "Packet captures (*.pcap)"),
                                                        nullptr,
                                                        QFileDialog::DontConfirmOverwrite);
    if (!chosen.isEmpty()) {
        m_file->setText(chosen);
    }
}

} // namespace PlasmaVm
