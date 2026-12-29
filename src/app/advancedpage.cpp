// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "advancedpage.h"

#include "config/allocator.h"
#include "config/hardware.h"
#include "dropdown.h"
#include "formgroups.h"
#include "host/hostuse.h"

#include <KLocalizedString>

#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFontDatabase>
#include <QFormLayout>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QSignalBlocker>

#include <algorithm>
#include <cmath>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

/// What a drop-down list of a processor function holds.
enum class Function {
    FromModel,
    On,
    Off
};
constexpr int NoWatchdog = -1;

QLabel *addNote(QFormLayout *form, const QString &name)
{
    auto *note = new QLabel(form->parentWidget());
    note->setObjectName(name);
    note->setWordWrap(true);
    note->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    note->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(QString(), note);
    return note;
}

QString titleOf(int table)
{
    switch (table) {
    case 0:
        return i18nc("@title:group", "Firmware (SMBIOS Type 0)");
    case 2:
        return i18nc("@title:group", "Main Board (SMBIOS Type 2)");
    default:
        return i18nc("@title:group", "Case (SMBIOS Type 3)");
    }
}

QString iconOf(int table)
{
    return table == 0 ? u"media-flash"_s : table == 2 ? u"cpu"_s : u"computer"_s;
}

QString labelOf(QLatin1StringView key)
{
    static const QHash<QLatin1StringView, QString> labels{
        {"manufacturer"_L1, i18nc("@label:textbox", "Manufacturer:")},
        {"vendor"_L1, i18nc("@label:textbox", "Vendor:")},
        {"product"_L1, i18nc("@label:textbox", "Product:")},
        {"version"_L1, i18nc("@label:textbox", "Version:")},
        {"date"_L1, i18nc("@label:textbox of the firmware", "Date (month/day/year):")},
        {"release"_L1, i18nc("@label:textbox of the firmware", "Release (such as 4.2):")},
        {"serial"_L1, i18nc("@label:textbox", "Serial number:")},
        {"asset"_L1, i18nc("@label:textbox", "Asset tag:")},
        {"location"_L1, i18nc("@label:textbox place of the main board in the case", "Location:")},
        {"sku"_L1, i18nc("@label:textbox", "SKU:")},
        {"family"_L1, i18nc("@label:textbox", "Family:")},
    };
    return labels.value(key);
}

} // namespace

AdvancedPage::AdvancedPage(QWidget *parent)
    : QScrollArea(parent)
    , m_known(Processor::knownFunctions(HostUse::thisComputer().root))
{
    setObjectName("advanced"_L1);
    setWidgetResizable(true);
    setFrameShape(QFrame::NoFrame);
    auto *content = new QWidget;
    auto *form = new QFormLayout(content);
    addProcessorFunctions(form);
    addHypervFunctions(form);
    addHostShare(form);
    addDevices(form);
    addIdentity(form);
    addArguments(form);
    setWidget(content);
    connect(this, &AdvancedPage::changed, this, &AdvancedPage::showNotes);
}

void AdvancedPage::addProcessorFunctions(QFormLayout *form)
{
    FormGroups::add(form, u"cpu"_s, i18nc("@title:group", "Processor Functions"));
    for (const Processor::KnownFunction &function : std::as_const(m_known)) {
        auto *list = new DropDown(form->parentWidget());
        list->setObjectName(u"function-"_s + function.name);
        list->setToolTip(function.explanation);
        list->addItem(i18nc("@item:inlistbox processor function", "As the processor model has it"), static_cast<int>(Function::FromModel));
        list->addItem(i18nc("@item:inlistbox processor function", "On"), static_cast<int>(Function::On));
        list->addItem(i18nc("@item:inlistbox processor function", "Off"), static_cast<int>(Function::Off));
        form->addRow(i18nc("@label:listbox %1 is a processor function", "%1:", function.label), list);
        connect(list, &QComboBox::activated, this, &AdvancedPage::changed);
        m_functions.append(list);
    }
    DropDown::alignWidths(m_functions);
    m_otherFunctions = new QLineEdit(form->parentWidget());
    m_otherFunctions->setObjectName("otherfunctions"_L1);
    m_otherFunctions->setPlaceholderText(i18nc("@info:placeholder", "Such as avx2=off, sha-ni=on"));
    m_otherFunctions->setToolTip(
        i18nc("@info:tooltip", "Any function by the name that QEMU gives it. The command \"qemu-system-x86_64 -cpu help\" lists them."));
    connect(m_otherFunctions, &QLineEdit::textEdited, this, &AdvancedPage::changed);
    form->addRow(i18nc("@label:textbox", "Other functions:"), m_otherFunctions);
    m_functionNote = addNote(form, u"functionnote"_s);
}

void AdvancedPage::addHostShare(QFormLayout *form)
{
    FormGroups::add(form, u"speedometer"_s, i18nc("@title:group", "Processors of This Computer"));
    m_limited = new QCheckBox(i18nc("@option:check", "Limit the processor time"), form->parentWidget());
    m_limited->setObjectName("limited"_L1);
    m_limited->setToolTip(i18nc(
        "@info:tooltip",
        "Keeps a busy virtual machine from slowing down this computer. The guest sees the same processors, only slower. This can be changed while it runs."));
    form->addRow(QString(), m_limited);
    m_limit = new QDoubleSpinBox(form->parentWidget());
    m_limit->setObjectName("limit"_L1);
    m_limit->setRange(Limits::MinLimitPercent / 100.0, Limits::MaxCpus);
    m_limit->setSingleStep(0.5);
    m_limit->setSuffix(i18nc("unit after a number", " processors"));
    m_limit->setAlignment(Qt::AlignRight);
    m_limit->setFocusPolicy(Qt::StrongFocus);
    m_limit->installEventFilter(this);
    form->addRow(i18nc("@label:spinbox", "At most:"), m_limit);
    connect(m_limited, &QCheckBox::toggled, m_limit, &QWidget::setEnabled);
    connect(m_limited, &QCheckBox::clicked, this, &AdvancedPage::changed);
    connect(m_limit, &QDoubleSpinBox::valueChanged, this, &AdvancedPage::changed);
    m_hostCpus = new QLineEdit(form->parentWidget());
    m_hostCpus->setObjectName("hostcpus"_L1);
    m_hostCpus->setPlaceholderText(i18nc("@info:placeholder", "All, or numbers such as 0-3,8"));
    m_hostCpus->setToolTip(i18nc("@info:tooltip", "The virtual machine stays on these processors. Other programs can still use them too."));
    connect(m_hostCpus, &QLineEdit::textEdited, this, &AdvancedPage::changed);
    form->addRow(i18nc("@label:textbox", "Only on processors:"), m_hostCpus);
    m_cpuNote = addNote(form, u"cpunote"_s);
}

void AdvancedPage::addDevices(QFormLayout *form)
{
    FormGroups::add(form, u"preferences-devices-tree"_s, i18nc("@title:group", "Devices for Special Uses"));
    m_iommu = new DropDown(form->parentWidget());
    m_iommu->setObjectName("iommu"_L1);
    m_iommu->setToolTip(i18nc("@info:tooltip",
                              "Lets the guest give its devices to virtual machines of its own. Only needed for that, and it makes the network and the disks a "
                              "little slower. With the one of VirtIO, a Linux guest only starts when its initramfs has the driver virtio_iommu."));
    for (const Iommu iommu : {Iommu::None, Iommu::Intel, Iommu::Virtio}) {
        m_iommu->addItem(Hardware::label(iommu), static_cast<int>(iommu));
    }
    connect(m_iommu, &QComboBox::activated, this, &AdvancedPage::changed);
    form->addRow(i18nc("@label:listbox", "IOMMU:"), m_iommu);
    m_watchdog = new DropDown(form->parentWidget());
    m_watchdog->setObjectName("watchdog"_L1);
    m_watchdog->setToolTip(i18nc("@info:tooltip",
                                 "For a guest that has to keep working without anybody looking at it. A program in the guest, such as systemd, has to report "
                                 "regularly. When it stops doing so, this happens."));
    m_watchdog->addItem(i18nc("@item:inlistbox watchdog", "Off"), NoWatchdog);
    for (const WatchdogAction action : {WatchdogAction::Reset, WatchdogAction::PowerOff, WatchdogAction::Pause, WatchdogAction::Report}) {
        m_watchdog->addItem(Hardware::label(action), static_cast<int>(action));
    }
    connect(m_watchdog, &QComboBox::activated, this, &AdvancedPage::changed);
    form->addRow(i18nc("@label:listbox", "When the guest hangs:"), m_watchdog);
    DropDown::alignWidths({m_iommu, m_watchdog});
    m_generationId = new QCheckBox(i18nc("@option:check", "VM generation ID, for Microsoft Windows"), form->parentWidget());
    m_generationId->setObjectName("generationid"_L1);
    m_generationId->setToolTip(i18nc("@info:tooltip",
                                     "Tells Microsoft Windows that it was put back to a snapshot or copied. A domain controller needs this to stay correct. "
                                     "For Microsoft Windows 8, Microsoft Windows Server 2012 and later."));
    connect(m_generationId, &QCheckBox::clicked, this, &AdvancedPage::changed);
    form->addRow(QString(), m_generationId);
}

void AdvancedPage::addHypervFunctions(QFormLayout *form)
{
    FormGroups::add(form, u"cpu"_s, i18nc("@title:group", "More Functions of Hyper-V"));
    const auto allFunctions = Hardware::hypervFunctions();
    for (const Hardware::HypervFunction &function : allFunctions) {
        auto *box = new QCheckBox(i18nc("@option:check a function of Hyper-V and the name QEMU has for it", "%1 (%2)", function.label, function.name),
                                  form->parentWidget());
        box->setObjectName(function.name);
        connect(box, &QCheckBox::clicked, this, &AdvancedPage::changed);
        form->addRow(QString(), box);
        m_hypervFunctions.append(box);
    }
}

void AdvancedPage::setHyperv(bool enabled)
{
    m_hyperv = enabled;
    showHypervFunctions();
}

void AdvancedPage::showHypervFunctions()
{
    const QList<Hardware::HypervFunction> functions = Hardware::hypervFunctions();
    for (qsizetype i = 0; i < functions.size(); ++i) {
        QCheckBox *box = m_hypervFunctions.at(i);
        const bool missing = !m_hypervPresent.isEmpty() && !m_hypervPresent.contains(functions.at(i).name);
        // What is on can always be switched off.
        box->setEnabled(m_hyperv && (!missing || box->isChecked()));
        QString text = functions.at(i).explanation;
        if (!m_hyperv) {
            text = i18nc("@info:tooltip", "Needs \"Functions of Hyper-V\" on the page Processors and Memory.") + u"\n\n"_s + text;
        } else if (missing) {
            text = i18nc("@info:tooltip", "The processor or the kernel of this computer, or its QEMU, does not have this.") + u"\n\n"_s + text;
        }
        box->setToolTip(text);
    }
}

void AdvancedPage::addIdentity(QFormLayout *form)
{
    FormGroups::add(form, u"documentinfo"_s, i18nc("@title:group", "Computer as the Guest Sees It (SMBIOS Type 1)"));
    const auto addText = [&](const QString &name, const QString &label) {
        auto *field = new QLineEdit(form->parentWidget());
        field->setObjectName(name);
        field->setMaxLength(Limits::MaxSmbiosText);
        field->setPlaceholderText(i18nc("@info:placeholder", "What QEMU says"));
        field->setToolTip(
            i18nc("@info:tooltip", "For software that only works on a certain computer. Microsoft Windows may ask to be activated again after a change."));
        connect(field, &QLineEdit::textEdited, this, &AdvancedPage::changed);
        form->addRow(label, field);
        return field;
    };
    QString group;
    const auto allFields = smbiosFields();
    for (const SmbiosField &field : allFields) {
        if (field.group != group) {
            group = field.group;
            FormGroups::add(form, iconOf(field.table), titleOf(field.table));
        }
        const QString name = u"smbios-"_s + (group.isEmpty() ? QString() : group + u'-') + field.key;
        m_smbios.append(addText(name, labelOf(field.key)));
    }
    FormGroups::add(form, u"document-edit"_s, i18nc("@title:group", "Texts of the Maker (SMBIOS Type 11)"));
    m_smbiosTexts = new QPlainTextEdit(form->parentWidget());
    m_smbiosTexts->setObjectName("smbios-texts"_L1);
    m_smbiosTexts->setTabChangesFocus(true);
    m_smbiosTexts->setPlaceholderText(i18n("One text per line"));
    m_smbiosTexts->setToolTip(i18nc("@info:tooltip", "Free texts, which some makers use for a license and some systems for settings at their first start."));
    m_smbiosTexts->setMaximumHeight(m_smbiosTexts->fontMetrics().lineSpacing() * 5);
    connect(m_smbiosTexts, &QPlainTextEdit::textChanged, this, &AdvancedPage::changed);
    form->addRow(i18nc("@label:textbox", "Texts:"), m_smbiosTexts);
}

void AdvancedPage::addArguments(QFormLayout *form)
{
    FormGroups::add(form, u"utilities-terminal"_s, i18nc("@title:group", "QEMU"));
    m_extraArgs = new QPlainTextEdit(form->parentWidget());
    m_extraArgs->setObjectName("extraargs"_L1);
    m_extraArgs->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_extraArgs->setTabChangesFocus(true);
    m_extraArgs->setPlaceholderText(i18n("One argument per line"));
    m_extraArgs->setToolTip(i18nc("@info:tooltip", "Added to the command line as they are. A mistake here can keep the virtual machine from starting."));
    m_extraArgs->setMinimumHeight(m_extraArgs->fontMetrics().lineSpacing() * 5);
    form->addRow(i18nc("@label:textbox", "Extra QEMU arguments:"), m_extraArgs);
}

bool AdvancedPage::eventFilter(QObject *watched, QEvent *event)
{
    // Scrolling through the page must not change the number that happens to come under the mouse.
    if (watched == m_limit && event->type() == QEvent::Wheel && !m_limit->hasFocus()) {
        event->ignore();
        return true;
    }
    return QScrollArea::eventFilter(watched, event);
}

void AdvancedPage::show(const VmConfig &config)
{
    const QSignalBlocker blocker(this);
    m_accel = config.machine.accel;
    // The chipset Q35 always has a watchdog, and QEMU resets the guest when it runs out.
    m_watchdog->setItemText(m_watchdog->findData(NoWatchdog),
                            config.machine.chipset == Chipset::Q35 ? i18nc("@item:inlistbox watchdog", "As the chipset does it: reset it")
                                                                   : i18nc("@item:inlistbox watchdog", "Off"));
    QList<CpuFeature> others = config.cpu.features;
    for (qsizetype i = 0; i < m_known.size(); ++i) {
        const auto feature = std::ranges::find(others, m_known.at(i).name, &CpuFeature::name);
        Function choice = Function::FromModel;
        if (feature != others.end()) {
            choice = feature->enabled ? Function::On : Function::Off;
            others.erase(feature);
        }
        m_functions.at(i)->setCurrentIndex(m_functions.at(i)->findData(static_cast<int>(choice)));
    }
    m_otherFunctions->setText(Processor::functionsText(others));
    const int percent = config.hostShare.limitPercent;
    m_limited->setChecked(percent != 0);
    m_limit->setEnabled(percent != 0);
    m_limit->setValue(percent == 0 ? 1 : percent / 100.0);
    m_hostCpus->setText(Processor::listText(config.hostShare.cpus));
    m_watchdog->setCurrentIndex(m_watchdog->findData(config.watchdog.enabled ? static_cast<int>(config.watchdog.action) : NoWatchdog));
    m_generation = config.machine.generationId.value_or(QUuid::createUuid());
    m_generationId->setChecked(config.machine.generationId.has_value());
    SmbiosConfig smbios = config.smbios;
    const QList<SmbiosField> fields = smbiosFields();
    for (qsizetype i = 0; i < fields.size(); ++i) {
        m_smbios.at(i)->setText(fields.at(i).text(smbios));
    }
    m_smbiosTexts->setPlainText(smbios.texts.join(u'\n'));
    const QList<Hardware::HypervFunction> functions = Hardware::hypervFunctions();
    for (qsizetype i = 0; i < functions.size(); ++i) {
        m_hypervFunctions.at(i)->setChecked(config.cpu.hypervFunctions.contains(functions.at(i).name));
    }
    setHyperv(config.cpu.hyperv);
    m_extraArgs->setPlainText(config.extraArgs.join(u'\n'));
    showMachine(config.machine);
    showNotes();
}

void AdvancedPage::showMachine(const MachineConfig &machine)
{
    m_iommu->setCurrentIndex(m_iommu->findData(static_cast<int>(machine.iommu)));
    m_iommu->setEnabled(machine.chipset == Chipset::Q35);
}

void AdvancedPage::setQemu(const QemuInfo &qemu)
{
    m_qemuNames = qemu.cpuFunctions;
    m_hypervPresent = qemu.hypervFunctions;
    showHypervFunctions();
    showNotes();
}

QList<CpuFeature> AdvancedPage::features() const
{
    QList<CpuFeature> result;
    for (qsizetype i = 0; i < m_known.size(); ++i) {
        const auto choice = static_cast<Function>(m_functions.at(i)->currentData().toInt());
        if (choice != Function::FromModel) {
            result.append(CpuFeature{m_known.at(i).name, choice == Function::On});
        }
    }
    return result + Processor::parseFunctions(m_otherFunctions->text(), m_qemuNames).value_or(QList<CpuFeature>());
}

void AdvancedPage::apply(VmConfig &config) const
{
    // In the order they had, so that opening the settings is no change.
    QList<CpuFeature> chosen = features();
    QStringList before;
    for (const CpuFeature &feature : std::as_const(config.cpu.features)) {
        before.append(feature.name);
    }
    std::ranges::stable_sort(chosen, {}, [&before](const CpuFeature &feature) {
        const qsizetype place = before.indexOf(feature.name);
        return place < 0 ? before.size() : place;
    });
    config.cpu.features = std::move(chosen);
    config.hostShare.limitPercent = m_limited->isChecked() ? static_cast<int>(std::lround(m_limit->value() * 100)) : 0;
    config.hostShare.cpus = Processor::parseList(m_hostCpus->text());
    config.machine.iommu = static_cast<Iommu>(m_iommu->currentData().toInt());
    config.machine.generationId = m_generationId->isChecked() ? std::optional(m_generation) : std::nullopt;
    const int action = m_watchdog->currentData().toInt();
    if (const Status set =
            Allocator::setWatchdog(config, action != NoWatchdog, action == NoWatchdog ? config.watchdog.action : static_cast<WatchdogAction>(action));
        !set) {
        // No place for the card: the check of the configuration then says what is wrong.
        config.watchdog.enabled = true;
    }
    const QList<SmbiosField> fields = smbiosFields();
    for (qsizetype i = 0; i < fields.size(); ++i) {
        fields.at(i).text(config.smbios) = m_smbios.at(i)->text();
    }
    config.smbios.texts = m_smbiosTexts->toPlainText().split(u'\n', Qt::SkipEmptyParts);
    config.cpu.hypervFunctions.clear();
    const QList<Hardware::HypervFunction> functions = Hardware::hypervFunctions();
    for (qsizetype i = 0; i < functions.size(); ++i) {
        if (m_hyperv && m_hypervFunctions.at(i)->isChecked()) {
            config.cpu.hypervFunctions.append(functions.at(i).name);
        }
    }
    config.extraArgs = m_extraArgs->toPlainText().split(u'\n', Qt::SkipEmptyParts);
}

QString AdvancedPage::problem() const
{
    if (const Result<QList<CpuFeature>> others = Processor::parseFunctions(m_otherFunctions->text(), m_qemuNames); !others) {
        return others.error().message;
    }
    if (!m_hostCpus->text().trimmed().isEmpty() && Processor::parseList(m_hostCpus->text()).isEmpty()) {
        return i18n("Write the processors of this computer as numbers, such as 0-3,8.");
    }
    return {};
}

void AdvancedPage::showNotes()
{
    const QString root = HostUse::thisComputer().root;
    QStringList notes;
    if (const Result<QList<CpuFeature>> others = Processor::parseFunctions(m_otherFunctions->text(), m_qemuNames); !others) {
        notes.append(others.error().message);
    }
    CpuConfig cpu;
    cpu.features = features();
    if (const QStringList missing = Processor::missingFunctions(cpu, root); m_accel == Accel::Kvm && !missing.isEmpty()) {
        notes.append(i18n("This computer does not have: %1. The guest runs without it.", missing.join(u", "_s)));
    }
    m_functionNote->setText(notes.join(u'\n'));
    m_functionNote->setVisible(!notes.isEmpty());

    const QList<int> online = Processor::online(root);
    QString text = online.isEmpty() ? QString() : i18n("This computer has the processors %1.", Processor::listText(online));
    const QList<int> chosen = Processor::parseList(m_hostCpus->text());
    QList<int> gone = chosen;
    gone.removeIf([&online](int number) {
        return online.contains(number);
    });
    if (!m_hostCpus->text().trimmed().isEmpty() && chosen.isEmpty()) {
        text = i18n("Write the processors of this computer as numbers, such as 0-3,8.");
    } else if (!online.isEmpty() && !gone.isEmpty()) {
        text += u' ' + i18n("Not there: %1.", Processor::listText(gone));
    } else if (const Processor::Kinds kinds = Processor::kinds(root); !kinds.efficient.isEmpty()) {
        text += u' ' + i18n("Fast ones: %1. Efficient ones: %2.", Processor::listText(kinds.fast), Processor::listText(kinds.efficient));
    }
    m_cpuNote->setText(text);
    m_cpuNote->setVisible(!text.isEmpty());
}

} // namespace PlasmaVm
