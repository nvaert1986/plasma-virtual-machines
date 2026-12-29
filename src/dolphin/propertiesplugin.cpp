// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "propertiesplugin.h"

#include "filekinds.h"

#include <KFileItem>
#include <KFormat>
#include <KLocalizedString>
#include <KPluginFactory>
#include <KPropertiesDialog>

#include <QFormLayout>
#include <QLabel>
#include <QLocale>
#include <QObject>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

// NOLINTNEXTLINE(misc-use-internal-linkage)
K_PLUGIN_CLASS_WITH_JSON(PropertiesPlugin, "propertiesplugin.json")

namespace
{

QString nameOfFormat(const QString &format)
{
    if (format == "vpc"_L1) {
        return u"VHD"_s;
    }
    if (format == "luks"_L1) {
        return i18nc("format of a disk image", "qcow2 in an encrypted container");
    }
    return format == "qcow2"_L1 ? format : format.toUpper();
}

QString sizeText(qint64 bytes)
{
    return KFormat().formatByteSize(static_cast<double>(bytes));
}

} // namespace

PropertiesPlugin::PropertiesPlugin(QObject *parent, const QVariantList & /*arguments*/)
    : KPropertiesDialogPlugin(parent)
{
    auto *dialog = qobject_cast<KPropertiesDialog *>(parent);
    if (dialog == nullptr || dialog->items().size() != 1 || !FileKinds::isDiskImage(dialog->item()) || Query::tool().isEmpty()) {
        return;
    }
    const QString path = FileKinds::pathOf(dialog->item());
    if (path.isEmpty()) {
        return;
    }
    m_page = new QWidget;
    m_page->setObjectName("virtualdisk"_L1);
    auto *layout = new QVBoxLayout(m_page);
    m_form = new QFormLayout;
    layout->addLayout(m_form);
    m_state = new QLabel(i18nc("@info", "Reading…"), m_page);
    m_state->setObjectName("state"_L1);
    m_state->setTextFormat(Qt::PlainText);
    m_state->setWordWrap(true);
    layout->addWidget(m_state);
    layout->addStretch();
    dialog->addPage(m_page, i18nc("@title:tab", "Virtual Disk"));

    Query::ask(m_page, {u"image"_s, u"info"_s, u"--json"_s, u"--"_s, path}, [this](const Query::Answer &answer) {
        const std::optional<Query::Properties> image = answer.ok ? Query::parseProperties(answer.output) : std::nullopt;
        if (image) {
            m_state->hide();
            show(*image);
        } else {
            m_state->setText(answer.ok ? i18n("The answer of plasma-vm could not be understood.") : answer.problem);
        }
    });
}

void PropertiesPlugin::addRow(const QString &label, const QString &text)
{
    auto *value = new QLabel(text, m_page);
    // Names come from the image.
    value->setTextFormat(Qt::PlainText);
    value->setTextInteractionFlags(Qt::TextSelectableByMouse);
    value->setWordWrap(true);
    m_form->addRow(label, value);
}

void PropertiesPlugin::show(const Query::Properties &image)
{
    addRow(i18nc("@label", "Format:"), nameOfFormat(image.format));
    addRow(i18nc("@label size of a disk", "Size for the guest:"),
           image.virtualSizeBytes ? sizeText(*image.virtualSizeBytes) : i18n("Not known without the password"));
    addRow(i18nc("@label", "Space in use:"), sizeText(image.actualSizeBytes));
    addRow(i18nc("@label", "Encrypted:"), image.encrypted ? i18nc("encrypted", "Yes") : i18nc("encrypted", "No"));
    if (!image.backingFile.isEmpty()) {
        addRow(i18nc("@label the image that this one builds on", "Builds on:"), image.backingFile);
    }
    if (image.users.isEmpty()) {
        addRow(i18nc("@label", "Used by:"), i18n("No virtual machine of this application"));
    }
    for (const Query::User &user : image.users) {
        auto *open = new QPushButton(QIcon::fromTheme(u"computer"_s), QString(user.name).replace(u'&', u"&&"_s), m_page);
        open->setObjectName("open"_L1);
        open->setToolTip(i18nc("@info:tooltip", "Show this virtual machine in the application"));
        open->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
        open->setEnabled(!Query::application().isEmpty());
        connect(open, &QPushButton::clicked, m_page, [page = m_page, uuid = user.uuid] {
            Query::openApplication(page->window(), {u"--show"_s, u"--vm"_s, uuid});
        });
        m_form->addRow(user.asBase ? i18nc("@label then a virtual machine whose disk builds on this image", "Needed by:")
                                   : i18nc("@label then a virtual machine", "Used by:"),
                       open);
    }
    if (!image.snapshots.isEmpty()) {
        auto *list = new QTreeWidget(m_page);
        list->setObjectName("snapshots"_L1);
        list->setHeaderLabels({i18nc("@title:column", "Snapshot"), i18nc("@title:column", "Made")});
        list->setRootIsDecorated(false);
        for (const Query::SnapshotLine &snapshot : image.snapshots) {
            new QTreeWidgetItem(list, {snapshot.name, QLocale().toString(snapshot.created, QLocale::ShortFormat)});
        }
        list->resizeColumnToContents(0);
        m_form->addRow(list);
    }
}

} // namespace PlasmaVm

#include "propertiesplugin.moc"
