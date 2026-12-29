// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "linkspage.h"

#include "config/allocator.h"
#include "config/hardware.h"
#include "dropdown.h"
#include "formgroups.h"
#include "host/hostcheck.h"
#include "wrappedlabel.h"

#include <KFile>
#include <KFormat>
#include <KLineEdit>
#include <KLocalizedString>
#include <KUrlRequester>

#include <QCheckBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr qint64 BytesPerMiB = 1024LL * 1024;
constexpr int UsualBlockMiB = 64;

QLabel *addNote(QFormLayout *form, const QString &text)
{
    auto *note = new WrappedLabel(text, form->parentWidget());
    // Otherwise the form keeps room for the lines that a very narrow window would need.
    note->setMinimumWidth(note->fontMetrics().averageCharWidth() * 60);
    note->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    note->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(QString(), note);
    return note;
}

} // namespace

LinksPage::LinksPage(QWidget *parent)
    : QScrollArea(parent)
{
    setObjectName("links"_L1);
    setWidgetResizable(true);
    setFrameShape(QFrame::NoFrame);
    auto *content = new QWidget;
    m_form = new QFormLayout(content);
    addViewer(m_form);
    addVsock(m_form);
    addMemoryBlock(m_form);
    addSmartcard(m_form);
    setWidget(content);
}

void LinksPage::addViewer(QFormLayout *form)
{
    FormGroups::add(form, u"krdc"_s, i18nc("@title:group", "Screen in Another Viewer"));
    m_spice = new QCheckBox(i18nc("@option:check", "Offer the screen over SPICE"), form->parentWidget());
    m_spice->setObjectName("spicescreen"_L1);
    m_spice->setToolTip(
        i18nc("@info:tooltip",
              "Next to the built-in screen, for the action \"Open in Another Viewer\" in the menu Screen. The clipboard and the sound stay with this "
              "application."));
    form->addRow(QString(), m_spice);
    addNote(form, i18n("Opens the screen, keyboard and mouse for your own programs on this computer, such as remote-viewer. No port is opened."));
}

void LinksPage::addVsock(QFormLayout *form)
{
    FormGroups::add(form, u"network-connect"_s, i18nc("@title:group", "Channel Without a Network (vsock)"));
    m_vsock = new QCheckBox(i18nc("@option:check", "Channel between the guest and this computer"), form->parentWidget());
    m_vsock->setObjectName("vsock"_L1);
    m_vsock->setToolTip(
        i18nc("@info:tooltip", "For programs that can use it, such as the SSH server of a new Linux system. The guest needs a driver, which Linux has."));
    connect(m_vsock, &QCheckBox::toggled, this, &LinksPage::showNumber);
    form->addRow(QString(), m_vsock);
    addNote(form, i18n("Opens the programs of this computer that answer on vsock to the guest, and those of the guest to this computer."));
    m_vsockNote = addNote(form, {});
    m_vsockNote->setObjectName("vsocknote"_L1);
}

void LinksPage::addMemoryBlock(QFormLayout *form)
{
    FormGroups::add(form, u"media-flash"_s, i18nc("@title:group", "Shared Memory (ivshmem)"));
    m_blockName = new QLineEdit(form->parentWidget());
    m_blockName->setObjectName("blockname"_L1);
    m_blockName->setPlaceholderText(i18nc("@info:placeholder", "None"));
    m_blockName->setToolTip(
        i18nc("@info:tooltip",
              "Your virtual machines with the same name here share the memory. The guest sees it as a PCI card, for which it needs a program or driver of "
              "its own."));
    form->addRow(i18nc("@label:textbox", "Name:"), m_blockName);
    m_blockSize = new DropDown(form->parentWidget());
    m_blockSize->setObjectName("blocksize"_L1);
    for (int size = 1; size <= Limits::MaxMemoryBlockMiB; size *= 2) {
        m_blockSize->addItem(KFormat().formatByteSize(static_cast<double>(size * BytesPerMiB), 0), size);
    }
    form->addRow(i18nc("@label:listbox", "Size:"), m_blockSize);
    connect(m_blockName, &QLineEdit::textChanged, this, [this](const QString &name) {
        m_blockSize->setEnabled(!name.isEmpty());
    });
    addNote(form, i18n("Opens this memory for every virtual machine that has the same name. Those guests can then influence each other."));
}

void LinksPage::addSmartcard(QFormLayout *form)
{
    FormGroups::add(form, u"secure-card"_s, i18nc("@title:group", "Smartcard Reader"));
    m_card = new DropDown(form->parentWidget());
    m_card->setObjectName("smartcard"_L1);
    for (const CardSource source : {CardSource::None, CardSource::Reader, CardSource::Certificates}) {
        m_card->addItem(Hardware::label(source), static_cast<int>(source));
    }
    connect(m_card, &QComboBox::currentIndexChanged, this, &LinksPage::showCard);
    form->addRow(i18nc("@label:listbox", "Reader:"), m_card);
    m_folder = new KUrlRequester(form->parentWidget());
    m_folder->setObjectName("cardfolder"_L1);
    m_folder->setMode(KFile::Directory | KFile::ExistingOnly | KFile::LocalOnly);
    m_folder->setToolTip(i18nc("@info:tooltip", "A folder with a database of NSS, which has the file cert9.db. The manual says how to make one."));
    m_folder->lineEdit()->setAccessibleName(i18nc("@label:chooser", "Folder"));
    m_folder->button()->setAccessibleName(i18nc("@action:button", "Choose Folder…"));
    form->addRow(i18nc("@label:chooser", "Folder:"), m_folder);
    const QStringList labels{i18nc("@label:textbox certificate", "To log in:"),
                             i18nc("@label:textbox certificate", "To sign:"),
                             i18nc("@label:textbox certificate", "To encrypt:")};
    for (const QString &label : labels) {
        auto *name = new QLineEdit(form->parentWidget());
        name->setObjectName(u"certificate%1"_s.arg(m_certificates.size()));
        name->setMaxLength(Limits::MaxCertificateName);
        name->setToolTip(i18nc("@info:tooltip", "The name of the certificate in the database. Its key has to be there too."));
        form->addRow(label, name);
        m_certificates.append(name);
    }
    addNote(form,
            i18n("Opens the card for the guest, which can use it with its PIN. Giving the real reader to the guest, on the page USB Devices, works with more "
                 "kinds of "
                 "cards."));
}

void LinksPage::showCard()
{
    const bool files = static_cast<CardSource>(m_card->currentData().toInt()) == CardSource::Certificates;
    m_form->setRowVisible(m_folder, files);
    for (QLineEdit *name : std::as_const(m_certificates)) {
        m_form->setRowVisible(name, files);
    }
}

qint64 LinksPage::number() const
{
    return m_number != 0 && !m_taken.contains(m_number) ? m_number : Allocator::freeVsockNumber(m_taken);
}

void LinksPage::showNumber()
{
    QStringList texts;
    if (m_vsock->isChecked()) {
        texts.append(i18n("This computer finds the guest under the number %1.", QString::number(number())));
        if (const CheckResult check = HostCheck::checkVsock(); check.level != CheckLevel::Ok) {
            texts.append(i18n("It does not work on this computer yet: %1 %2", check.message, check.fix));
        }
    }
    m_vsockNote->setText(texts.join(u' '));
    m_vsockNote->setVisible(!texts.isEmpty());
}

void LinksPage::setTakenNumbers(const QSet<qint64> &numbers)
{
    m_taken = numbers;
    showNumber();
}

void LinksPage::show(const VmConfig &config)
{
    m_spice->setChecked(config.spiceScreen);
    m_number = config.vsock.number;
    m_vsock->setChecked(m_number != 0);
    showNumber();
    m_blockName->setText(config.memoryBlock.name);
    m_blockSize->setCurrentIndex(std::max(0, m_blockSize->findData(config.memoryBlock.name.isEmpty() ? UsualBlockMiB : config.memoryBlock.sizeMiB)));
    m_blockSize->setEnabled(!config.memoryBlock.name.isEmpty());
    m_card->setCurrentIndex(m_card->findData(static_cast<int>(config.smartcard.source)));
    m_folder->setText(config.smartcard.folder);
    const QStringList names = config.smartcard.certificates.isEmpty() ? Hardware::usualCertificates() : config.smartcard.certificates;
    for (qsizetype i = 0; i < m_certificates.size(); ++i) {
        m_certificates.at(i)->setText(names.value(i));
    }
    showCard();
}

Status LinksPage::apply(VmConfig &config) const
{
    config.spiceScreen = m_spice->isChecked();
    if (const Status set = Allocator::setVsock(config, m_vsock->isChecked() ? number() : 0); !set) {
        return set;
    }
    if (const Status set = Allocator::setMemoryBlock(config, m_blockName->text().trimmed(), m_blockSize->currentData().toInt()); !set) {
        return set;
    }
    SmartcardConfig card{static_cast<CardSource>(m_card->currentData().toInt())};
    if (card.source == CardSource::Certificates) {
        card.folder = m_folder->text().trimmed();
        for (const QLineEdit *name : m_certificates) {
            card.certificates.append(name->text().trimmed());
        }
    }
    return Allocator::setSmartcard(config, card);
}

} // namespace PlasmaVm
