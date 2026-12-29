// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "importdialog.h"

#include "newvmname.h"
#include "registry/groups.h"
#include "wrappedlabel.h"

#include <KLocalizedString>
#include <KUrlRequester>

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr qsizetype MostLinesWithoutScrolling = 14;

} // namespace

ImportDialog::ImportDialog(QString file, const VmImport::Preview &preview, QStringList taken, const QString &location, QWidget *parent)
    : QDialog(parent)
    , m_file(std::move(file))
    , m_taken(std::move(taken))
    , m_isGroup(preview.isGroup)
    , m_name(new QLineEdit(this))
    , m_keepAddresses(new QCheckBox(i18nc("@option:check", "Keep the MAC addresses of the network cards"), this))
    , m_location(new KUrlRequester(this))
    , m_problem(new WrappedLabel(QString(), this))
{
    setWindowTitle(i18nc("@title:window", "Import %1", QFileInfo(m_file).fileName()));
    auto *layout = new QVBoxLayout(this);
    auto *form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    layout->addLayout(form);
    m_name->setObjectName("importname"_L1);
    m_name->setText(preview.name);
    form->addRow(m_isGroup ? i18nc("@label:textbox", "Name of the group:") : i18nc("@label:textbox", "Name:"), m_name);
    m_location->setObjectName("importlocation"_L1);
    m_location->setMode(KFile::Directory | KFile::ExistingOnly | KFile::LocalOnly);
    m_location->setUrl(QUrl::fromLocalFile(location));
    form->addRow(i18nc("@label:chooser", "Location:"), m_location);

    m_keepAddresses->setObjectName("importaddresses"_L1);
    m_keepAddresses->setToolTip(i18nc("@info:tooltip", "Not when the same virtual machines are in the same network already"));
    m_keepAddresses->setVisible(m_isGroup);
    if (m_isGroup) {
        form->addRow(QString(), m_keepAddresses);
    }

    // The lists come from the file and can be long.
    auto *lists = new QWidget(this);
    auto *listForm = new QFormLayout(lists);
    listForm->setContentsMargins({});
    listForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    const auto addList = [this, listForm](const QString &title, const QStringList &lines) {
        if (lines.isEmpty()) {
            return;
        }
        auto *label = new WrappedLabel(lines.join(u'\n'), this);
        label->setTextFormat(Qt::PlainText);
        label->setMinimumWidth(fontMetrics().averageCharWidth() * 60);
        listForm->addRow(title, label);
    };
    addList(i18nc("@label what an import takes from a virtual machine", "Taken over:"), preview.taken);
    addList(i18nc("@label what an import changes in a virtual machine", "Becomes something else:"), preview.changed);
    addList(i18nc("@label what an import does not take from a virtual machine", "Left out:"), preview.leftOut);
    if (preview.taken.size() + preview.changed.size() + preview.leftOut.size() <= MostLinesWithoutScrolling) {
        layout->addWidget(lists, 1);
    } else {
        auto *scroll = new QScrollArea(this);
        scroll->setObjectName("importlists"_L1);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
        scroll->setWidgetResizable(true);
        scroll->setWidget(lists);
        ensurePolished();
        listForm->activate();
        scroll->setMinimumSize(listForm->totalMinimumSize().width() + scroll->verticalScrollBar()->sizeHint().width() + fontMetrics().averageCharWidth(),
                               fontMetrics().height() * 20);
        layout->addWidget(scroll, 1);
    }
    m_problem->setObjectName("importproblem"_L1);
    layout->addWidget(m_problem);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    m_ok->setText(i18nc("@action:button", "Import"));
    m_ok->setIcon(QIcon::fromTheme(u"document-import"_s));
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_name, &QLineEdit::textChanged, this, &ImportDialog::check);
    connect(m_location, &KUrlRequester::textChanged, this, &ImportDialog::check);
    m_name->selectAll();
    m_name->setFocus();
    check();
}

VmImport::Request ImportDialog::request() const
{
    return {m_file, m_name->text().trimmed(), m_location->url().toLocalFile(), Accel::Kvm, m_keepAddresses->isChecked()};
}

void ImportDialog::check()
{
    const VmImport::Request wanted = request();
    // The names of the virtual machines of a group are changed when they have to be.
    const QString problem = !m_isGroup ? problemWithNewVm(wanted.name, wanted.location, m_taken)
        : !Groups::isName(wanted.name) || m_taken.contains(wanted.name, Qt::CaseInsensitive)
        ? i18n("There is a group with this name already, or a group cannot have it.")
        : problemWithLocation(wanted.location);
    m_problem->setText(problem);
    m_problem->setVisible(!problem.isEmpty());
    m_ok->setEnabled(problem.isEmpty());
}

} // namespace PlasmaVm
