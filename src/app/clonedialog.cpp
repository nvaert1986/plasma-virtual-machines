// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "clonedialog.h"

#include "networklinkedit.h"
#include "newvmname.h"
#include "processorfields.h"
#include "qemu/commandline.h"
#include "sizeedit.h"
#include "wrappedlabel.h"

#include <KLocalizedString>
#include <KUrlRequester>

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

/// "name-clone", or with a number.
constexpr qint64 BytesPerMiB = 1024LL * 1024;

QString freeName(const QString &name, const QStringList &taken, bool fromTemplate)
{
    const QString base = name.left(52) + (fromTemplate ? u"-vm"_s : u"-clone"_s);
    QString proposal = base;
    for (int number = 2; taken.contains(proposal, Qt::CaseInsensitive); ++number) {
        proposal = u"%1-%2"_s.arg(base).arg(number);
    }
    return proposal;
}

} // namespace

CloneDialog::CloneDialog(const KnownVm &vm, const VmCopy::ClonePreview &preview, const QStringList &taken, QWidget *parent)
    : QDialog(parent)
    , m_original(vm.validConfig())
    , m_taken(taken)
    , m_name(new QLineEdit(this))
    , m_location(new KUrlRequester(this))
    , m_full(new QRadioButton(i18nc("@option:radio", "Full copy"), this))
    , m_linked(new QRadioButton(i18nc("@option:radio", "Linked clone"), this))
    , m_problem(new WrappedLabel(QString(), this))
{
    const QString original = m_original.name;
    const bool fromTemplate = m_original.isTemplate;
    setWindowTitle(fromTemplate ? i18nc("@title:window", "New From %1", original) : i18nc("@title:window", "Clone %1", original));
    auto *layout = new QVBoxLayout(this);
    auto *form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    layout->addLayout(form);
    m_name->setObjectName("clonename"_L1);
    m_name->setText(freeName(original, taken, fromTemplate));
    form->addRow(i18nc("@label:textbox", "Name:"), m_name);
    m_location->setObjectName("clonelocation"_L1);
    m_location->setMode(KFile::Directory | KFile::ExistingOnly | KFile::LocalOnly);
    m_location->setUrl(QUrl::fromLocalFile(QFileInfo(vm.folder).path()));
    form->addRow(i18nc("@label:chooser", "Location:"), m_location);
    if (fromTemplate) {
        addWishes(form, preview);
    } else {
        addKinds(form, preview);
    }
    if (!preview.shared.isEmpty()) {
        form->addRow(i18nc("@label what a clone of a virtual machine can do", "It can also:"), new WrappedLabel(preview.shared.join(u'\n'), this));
    }
    if (!preview.leftOut.isEmpty()) {
        form->addRow(i18nc("@label what a clone of a virtual machine does not have", "It does not get:"), new WrappedLabel(preview.leftOut.join(u'\n'), this));
    }
    if (preview.hasTpm) {
        form->addRow(i18nc("@label", "TPM:"), new WrappedLabel(VmCopy::tpmText(), this));
    }
    const QList<WrappedLabel *> labels = findChildren<WrappedLabel *>();
    for (WrappedLabel *label : labels) {
        label->setTextFormat(Qt::PlainText);
    }
    m_problem->setObjectName("cloneproblem"_L1);
    layout->addWidget(m_problem);
    layout->addStretch();

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    m_ok->setText(fromTemplate ? i18nc("@action:button", "Create") : i18nc("@action:button", "Clone"));
    m_ok->setIcon(QIcon::fromTheme(fromTemplate ? u"list-add"_s : u"edit-copy"_s));
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_name, &QLineEdit::textChanged, this, &CloneDialog::check);
    connect(m_location, &KUrlRequester::textChanged, this, &CloneDialog::check);
    m_name->selectAll();
    m_name->setFocus();
    check();
}

WrappedLabel *CloneDialog::addNote(QFormLayout *form, const QString &text)
{
    auto *note = new WrappedLabel(text, this);
    note->setTextFormat(Qt::PlainText);
    note->setMinimumWidth(fontMetrics().averageCharWidth() * 60);
    form->addRow(QString(), note);
    return note;
}

void CloneDialog::addKinds(QFormLayout *form, const VmCopy::ClonePreview &preview)
{
    m_full->setObjectName("clonefull"_L1);
    m_full->setChecked(true);
    form->addRow(i18nc("@label", "Kind:"), m_full);
    addNote(form, i18n("Has disks of its own and does not need the original."));
    m_linked->setObjectName("clonelinked"_L1);
    m_linked->setEnabled(preview.linkObstacle.isEmpty());
    form->addRow(QString(), m_linked);
    addNote(form,
            preview.linkObstacle.isEmpty() ? i18n("Ready at once and small, because it keeps only what differs from the original. The original can still be "
                                                  "used, but it cannot be deleted while the clone exists.")
                                           : preview.linkObstacle);
}

void CloneDialog::addWishes(QFormLayout *form, const VmCopy::ClonePreview &preview)
{
    m_full->hide();
    m_linked->hide();
    m_processors = new ProcessorFields(form, ProcessorFields::Detail::SocketsAndCores, this);
    m_processors->show(m_original.cpu);
    m_memory = new SizeEdit({SizeEdit::Unit::MiB, SizeEdit::Unit::GiB}, Limits::MinMemoryMiB * BytesPerMiB, Limits::MaxMemoryMiB * BytesPerMiB, this);
    m_memory->setName(i18nc("@label:spinbox", "Memory"));
    m_memory->setObjectName("clonememory"_L1);
    m_memory->setBytes(m_original.memory.sizeMiB * BytesPerMiB);
    form->addRow(i18nc("@label:spinbox", "Memory:"), m_memory);
    if (!m_original.nics.isEmpty()) {
        m_network = new NetworkLinkEdit(this);
        m_network->setObjectName("clonenetwork"_L1);
        m_network->setLink(VmManager::linkOf(m_original.nics.constFirst()));
        form->addRow(i18nc("@label:listbox", "Network:"), m_network);
    }
    m_complete = new QCheckBox(i18nc("@option:check", "Copy the disks completely"), this);
    m_complete->setObjectName("clonecomplete"_L1);
    m_complete->setChecked(!preview.linkObstacle.isEmpty());
    m_complete->setEnabled(preview.linkObstacle.isEmpty());
    form->addRow(i18nc("@label", "Disks:"), m_complete);
    addNote(form,
            preview.linkObstacle.isEmpty()
                ? i18n("Without this it is ready at once and small, because it keeps only what differs from the template. The template "
                       "cannot be deleted then.")
                : preview.linkObstacle);
    if (CommandLine::needsDiskKey(m_original)) {
        addNote(form, i18n("The disks are encrypted, and have the password of the template until you change it."));
    }
}

VmCopy::CloneRequest CloneDialog::request() const
{
    VmCopy::CloneRequest wanted;
    wanted.name = m_name->text().trimmed();
    wanted.location = m_location->url().toLocalFile();
    wanted.linked = m_complete != nullptr ? !m_complete->isChecked() : m_linked->isChecked();
    if (m_processors != nullptr) {
        CpuConfig cpu = m_original.cpu;
        m_processors->apply(cpu);
        wanted.sockets = cpu.sockets;
        wanted.cores = cpu.cores;
        wanted.memoryMiB = m_memory->bytes() / BytesPerMiB;
    }
    if (m_network != nullptr) {
        wanted.nicLink = m_network->link();
    }
    return wanted;
}

void CloneDialog::check()
{
    const VmCopy::CloneRequest wanted = request();
    const QString problem = problemWithNewVm(wanted.name, wanted.location, m_taken);
    m_problem->setText(problem);
    m_problem->setVisible(!problem.isEmpty());
    m_ok->setEnabled(problem.isEmpty());
}

} // namespace PlasmaVm
