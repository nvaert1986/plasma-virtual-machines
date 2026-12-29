// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "serialtab.h"

#include "dropdown.h"

#include "util/paths.h"

#include <KLocalizedString>
#include <KParts/ReadOnlyPart>
#include <KPluginFactory>
#include <KPluginMetaData>
#include <kde_terminal_interface.h>

#include <QLabel>
#include <QPushButton>
#include <QStackedWidget>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

SerialTab::SerialTab(QWidget *parent)
    : QWidget(parent)
    , m_component(u"kf6/parts/konsolepart"_s)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    // Only there when the guest has several ports that are shown here (SER-13).
    m_ports = new DropDown(this);
    m_ports->setObjectName("ports"_L1);
    m_ports->setAccessibleName(i18nc("@label:listbox", "Serial port"));
    m_ports->hide();
    connect(m_ports, &QComboBox::activated, this, &SerialTab::open);
    layout->addWidget(m_ports, 0, Qt::AlignLeft);
    m_stack = new QStackedWidget(this);
    layout->addWidget(m_stack);
    auto *page = new QWidget(m_stack);
    auto *pageLayout = new QVBoxLayout(page);
    m_label = new QLabel(page);
    m_label->setObjectName("placeholder"_L1);
    m_label->setTextFormat(Qt::PlainText);
    m_label->setAlignment(Qt::AlignCenter);
    m_label->setWordWrap(true);
    m_connect = new QPushButton(QIcon::fromTheme(u"utilities-terminal"_s), i18nc("@action:button", "Connect"), page);
    connect(m_connect, &QPushButton::clicked, this, &SerialTab::open);
    pageLayout->addStretch();
    pageLayout->addWidget(m_label);
    pageLayout->addWidget(m_connect, 0, Qt::AlignHCenter);
    pageLayout->addStretch();
    m_stack->addWidget(page);
    showText(i18n("The virtual machine is not running."), false);
}

SerialTab::~SerialTab()
{
    close();
}

void SerialTab::setComponent(const QString &pluginId)
{
    m_component = pluginId;
}

void SerialTab::showText(const QString &text, bool offerConnect)
{
    m_label->setText(text);
    m_connect->setVisible(offerConnect);
    m_stack->setCurrentIndex(0);
}

void SerialTab::setVm(const VmEntry *entry)
{
    const bool usable = entry != nullptr && entry->vm.usable();
    const QUuid uuid = usable ? entry->vm.validConfig().uuid : QUuid();
    const bool running = usable && (entry->state() == VmState::Running || entry->state() == VmState::Paused || entry->state() == VmState::Stopping);
    if (uuid == m_uuid && running == m_running) {
        return;
    }
    close();
    m_uuid = uuid;
    m_running = running;
    const QList<SerialConfig> serials = usable ? entry->vm.validConfig().serials : QList<SerialConfig>();
    // A port of the computer belongs to the guest alone (SER-14).
    m_ports->clear();
    for (qsizetype i = 0; i < serials.size(); ++i) {
        if (serials.at(i).backend == SerialBackend::Socket) {
            m_ports->addItem(QIcon::fromTheme(u"utilities-terminal"_s), i18nc("names of a serial port", "Port %1 (COM%1, ttyS%2)", i + 1, i), i);
        }
    }
    m_ports->setVisible(running && m_ports->count() > 1);
    m_ended = false;
    if (!running) {
        showText(i18n("The virtual machine is not running."), false);
    } else if (serials.isEmpty()) {
        showText(i18n("The virtual machine has no serial port."), false);
    } else if (m_ports->count() == 0) {
        showText(i18n("The serial port of the virtual machine is connected to %1 of this computer.", serials.constFirst().device), false);
    } else if (isVisible()) {
        open();
    }
}

void SerialTab::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (m_running && m_ports->count() > 0 && !m_part && !m_ended) {
        open();
    }
}

void SerialTab::open()
{
    close();
    const KPluginMetaData component(m_component);
    if (!component.isValid()) {
        showText(i18n("The serial console needs Konsole, which is not installed. In a terminal, \"plasma-vm console\" does the same."), false);
        return;
    }
    const auto created = KPluginFactory::instantiatePlugin<KParts::ReadOnlyPart>(component, this);
    auto *terminal = qobject_cast<TerminalInterface *>(created.plugin);
    if (terminal == nullptr) {
        delete created.plugin;
        showText(i18n("The terminal component of Konsole cannot be loaded: %1", created.errorString), false);
        return;
    }
    m_part = created.plugin;
    // The component removes itself when the program in it ends.
    connect(m_part, &QObject::destroyed, this, [this] {
        m_ended = true;
        showText(m_running ? i18n("The serial console was closed.") : i18n("The virtual machine is not running."), m_running);
    });
    m_stack->addWidget(m_part->widget());
    m_stack->setCurrentWidget(m_part->widget());
    setFocusProxy(m_part->widget());
    const QString program = Paths::cliBinary();
    terminal->startProgram(program, {program, u"console"_s, u"--serial"_s, m_ports->currentData().toString(), Paths::uuidText(m_uuid)});
}

void SerialTab::close()
{
    if (m_part) {
        m_part->disconnect(this);
        delete m_part.data();
    }
}

} // namespace PlasmaVm
