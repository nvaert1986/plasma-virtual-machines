// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "networklinkedit.h"

#include "choices.h"
#include "dropdown.h"
#include "host/hostnetwork.h"
#include "host/hostsetup.h"
#include "linkqualitydialog.h"
#include "manage/inventory.h"
#include "messages.h"
#include "util/background.h"
#include "wrappedlabel.h"

#include <KLocalizedString>

#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

/// A list of names that also takes one that is not in it.
QComboBox *makeNames(QWidget *parent, const QString &objectName, const QString &placeholder)
{
    auto *box = new DropDown(parent);
    box->setObjectName(objectName);
    box->setEditable(true);
    box->setInsertPolicy(QComboBox::NoInsert);
    box->lineEdit()->setPlaceholderText(placeholder);
    box->lineEdit()->setMaxLength(32);
    box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    box->setMinimumContentsLength(12);
    return box;
}

void fillNames(QComboBox *box, const QStringList &names, const QString &current)
{
    const QSignalBlocker blocker(box);
    box->clear();
    box->addItems(names);
    box->setCurrentIndex(static_cast<int>(names.indexOf(current)));
    box->setEditText(current);
}

} // namespace

QString connectionText(const VmManager::NicLink &link)
{
    switch (link.backend) {
    case NicBackend::None:
        return i18nc("network card", "Not connected");
    case NicBackend::Passt:
        return i18nc("network card", "NAT");
    case NicBackend::Bridge:
        return i18nc("network card", "Bridge %1", link.bridge);
    case NicBackend::Internal:
        break;
    }
    QString network;
    switch (link.port.use) {
    case PortUse::All:
        network = i18nc("network card", "Internal network %1", link.network);
        break;
    case PortUse::Vlan:
        network = i18nc("network card", "Internal network %1, VLAN %2", link.network, QString::number(link.port.vlan));
        break;
    case PortUse::Trunk:
        network = i18nc("network card, %2 is a list of VLANs", "Internal network %1, trunk with VLANs %2", link.network, link.port.trunk);
        break;
    case PortUse::Mirror:
        network = i18nc("network card that gets copies of traffic", "Internal network %1, mirror port", link.network);
        break;
    }
    if (link.port.toGuest != LinkQuality{} || link.port.fromGuest != LinkQuality{}) {
        network = i18nc("network card, %1 is its network", "%1, bad cable", network);
    }
    return link.hostInterface.isEmpty() ? network
                                        : i18nc("network card, %1 is a network, %2 an interface of the computer", "%1, with this computer (%2)", network, link.hostInterface);
}

NetworkLinkEdit::NetworkLinkEdit(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *row = new QHBoxLayout;
    layout->addLayout(row);
    m_kind = new DropDown(this);
    m_kind->setObjectName("linkkind"_L1);
    m_kind->addItem(i18nc("@item:inlistbox network", "NAT"), static_cast<int>(NicBackend::Passt));
    m_kind->addItem(i18nc("@item:inlistbox network", "Bridge"), static_cast<int>(NicBackend::Bridge));
    m_kind->addItem(i18nc("@item:inlistbox network", "Internal network"), static_cast<int>(NicBackend::Internal));
    m_kind->addItem(i18nc("@item:inlistbox network", "Not connected"), static_cast<int>(NicBackend::None));
    row->addWidget(m_kind);
    m_bridge = makeNames(this, u"linkbridge"_s, i18nc("@info:placeholder", "Name of the bridge"));
    m_network = makeNames(this, u"linknetwork"_s, i18nc("@info:placeholder", "Name of the network"));
    m_bridge->setAccessibleName(i18nc("@label:listbox", "Bridge"));
    m_network->setAccessibleName(i18nc("@label:listbox", "Internal network"));
    row->addWidget(m_bridge);
    row->addWidget(m_network);
    row->addStretch();
    layout->addWidget(makePortRow());

    auto *hostRow = new QHBoxLayout;
    layout->addLayout(hostRow);
    m_hostLabel = new QLabel(i18nc("@label:listbox", "This computer takes part through:"), this);
    m_hostInterface = makeNames(this, u"linkhostinterface"_s, i18nc("@info:placeholder", "Not at all"));
    m_hostLabel->setBuddy(m_hostInterface);
    hostRow->addWidget(m_hostLabel);
    hostRow->addWidget(m_hostInterface);
    hostRow->addStretch();

    m_note = new WrappedLabel({}, this);
    m_note->setObjectName("linknote"_L1);
    m_note->setTextFormat(Qt::PlainText);
    m_note->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    layout->addWidget(m_note);

    auto *prepareRow = new QHBoxLayout;
    layout->addLayout(prepareRow);
    m_addressLabel = new QLabel(i18nc("@label:textbox", "Address of this computer:"), this);
    m_address = new QLineEdit(this);
    m_address->setObjectName("linkaddress"_L1);
    m_address->setMaxLength(18);
    m_addressLabel->setBuddy(m_address);
    m_prepare = new QPushButton(this);
    m_prepare->setObjectName("linkprepare"_L1);
    m_prepare->setAutoDefault(false);
    prepareRow->addWidget(m_addressLabel);
    prepareRow->addWidget(m_address);
    prepareRow->addWidget(m_prepare);
    prepareRow->addStretch();
    connect(m_prepare, &QPushButton::clicked, this, &NetworkLinkEdit::prepareHost);

    connect(m_kind, &QComboBox::currentIndexChanged, this, [this] {
        // A sensible name to begin with.
        const auto kind = chosen<NicBackend>(m_kind);
        if (kind == NicBackend::Bridge && m_bridge->currentText().isEmpty() && m_bridge->count() > 0) {
            const QSignalBlocker blocker(m_bridge);
            m_bridge->setCurrentIndex(0);
        }
        if (kind == NicBackend::Internal && m_network->currentText().isEmpty()) {
            const QSignalBlocker blocker(m_network);
            m_network->setEditText(m_known.isEmpty() ? u"internal"_s : m_known.constFirst());
        }
        edited();
    });
    for (QComboBox *box : {m_bridge, m_network, m_hostInterface}) {
        connect(box, &QComboBox::currentTextChanged, this, &NetworkLinkEdit::edited);
    }
    setLink({});
    runInBackground(
        this,
        [] {
            QList<KnownCard> cards;
            const Result<Inventory> inventory = Inventory::load();
            for (const KnownVm &vm : inventory ? inventory->discovery.vms : QList<KnownVm>()) {
                for (const NicConfig &nic : vm.config ? vm.config->nics : QList<NicConfig>()) {
                    if (nic.backend == NicBackend::Internal) {
                        cards.append({nic.network, i18nc("%1 is a virtual machine, %2 its network card", "%1: %2", vm.config->name, nic.id), vm.config->uuid, nic.id});
                    }
                }
            }
            return cards;
        },
        [this](const QList<KnownCard> &cards) {
            setKnownCards(cards);
        });
}

QWidget *NetworkLinkEdit::makePortRow()
{
    m_portRow = new QWidget(this);
    auto *row = new QHBoxLayout(m_portRow);
    row->setContentsMargins(0, 0, 0, 0);
    m_use = new DropDown(m_portRow);
    m_use->setObjectName("linkuse"_L1);
    m_use->setAccessibleName(i18nc("@label:listbox", "Port in the network"));
    m_use->addItem(i18nc("@item:inlistbox port of a network", "All traffic"), static_cast<int>(PortUse::All));
    m_use->addItem(i18nc("@item:inlistbox port of a network", "One VLAN"), static_cast<int>(PortUse::Vlan));
    m_use->addItem(i18nc("@item:inlistbox port of a network", "Trunk with VLANs"), static_cast<int>(PortUse::Trunk));
    m_use->addItem(i18nc("@item:inlistbox port of a network", "Mirror port"), static_cast<int>(PortUse::Mirror));
    row->addWidget(m_use);

    m_card = new DropDown(m_portRow);
    m_card->setObjectName("linkcard"_L1);
    m_card->setAccessibleName(i18nc("@label:listbox", "What the mirror port copies"));
    m_card->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_card->setMinimumContentsLength(16);
    row->addWidget(m_card);
    m_vlan = new QSpinBox(m_portRow);
    m_vlan->setObjectName("linkvlan"_L1);
    m_vlan->setRange(1, Limits::MaxVlan);
    m_vlan->setAccessibleName(i18nc("@label:spinbox", "VLAN"));
    m_vlan->setPrefix(i18nc("@label:spinbox prefix", "VLAN "));
    row->addWidget(m_vlan);
    m_trunk = new QLineEdit(m_portRow);
    m_trunk->setObjectName("linktrunk"_L1);
    m_trunk->setAccessibleName(i18nc("@label:textbox", "VLANs of the trunk"));
    m_trunk->setPlaceholderText(i18nc("@info:placeholder a list of VLANs", "10,20-30"));
    m_trunk->setToolTip(i18nc("@info:tooltip", "The virtual machine gets these VLANs with their tags, and can send in no others."));
    row->addWidget(m_trunk);
    m_untaggedLabel = new QLabel(i18nc("@label:spinbox VLAN of frames without a tag", "Without a tag:"), m_portRow);
    m_untagged = new QSpinBox(m_portRow);
    m_untagged->setObjectName("linkuntagged"_L1);
    m_untagged->setRange(0, Limits::MaxVlan);
    m_untagged->setSpecialValueText(i18nc("@item:valuesuffix no VLAN", "None"));
    m_untagged->setPrefix(i18nc("@label:spinbox prefix", "VLAN "));
    m_untagged->setToolTip(i18nc("@info:tooltip", "The VLAN of the frames that the virtual machine sends and gets without a tag. With None such frames do not pass."));
    m_untaggedLabel->setBuddy(m_untagged);
    row->addWidget(m_untaggedLabel);
    row->addWidget(m_untagged);
    m_quality = new QPushButton(m_portRow);
    m_quality->setObjectName("linkquality"_L1);
    m_quality->setAutoDefault(false);
    m_quality->setToolTip(i18nc("@info:tooltip", "Gives the cable a delay, loss or a low speed, for testing"));
    row->addWidget(m_quality);
    row->addStretch();

    // The cards to copy are those of the network.
    connect(m_network, &QComboBox::currentTextChanged, this, [this] {
        fillCards(port().mirror);
    });
    connect(m_use, &QComboBox::currentIndexChanged, this, &NetworkLinkEdit::edited);
    connect(m_card, &QComboBox::currentIndexChanged, this, &NetworkLinkEdit::edited);
    connect(m_vlan, &QSpinBox::valueChanged, this, &NetworkLinkEdit::edited);
    connect(m_untagged, &QSpinBox::valueChanged, this, &NetworkLinkEdit::edited);
    connect(m_trunk, &QLineEdit::textEdited, this, &NetworkLinkEdit::edited);
    connect(m_quality, &QPushButton::clicked, this, &NetworkLinkEdit::editQuality);
    return m_portRow;
}

void NetworkLinkEdit::editQuality()
{
    auto *dialog = new LinkQualityDialog(m_toGuest, m_fromGuest, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &QDialog::accepted, this, [this, dialog] {
        m_toGuest = dialog->toGuest();
        m_fromGuest = dialog->fromGuest();
        edited();
    });
    dialog->open();
}

void NetworkLinkEdit::setKnownCards(const QList<KnownCard> &cards)
{
    m_cards = cards;
    m_known.clear();
    for (const KnownCard &card : cards) {
        if (!m_known.contains(card.network)) {
            m_known.append(card.network);
        }
    }
    m_known.sort();
    fillNames(m_network, m_known, m_network->currentText());
    fillCards(port().mirror);
    showFields();
}

void NetworkLinkEdit::fillCards(const MirrorSource &current)
{
    const QSignalBlocker blocker(m_card);
    m_card->clear();
    m_card->addItem(i18nc("@item:inlistbox what a mirror port copies", "Of one VLAN"));
    const QString network = m_network->currentText().trimmed();
    int chosenRow = 0;
    const auto add = [this, &current, &chosenRow](const QString &text, const QUuid &vm, const QString &nic) {
        m_card->addItem(text, QVariantList{vm, nic});
        if (vm == current.vm && nic == current.nic) {
            chosenRow = m_card->count() - 1;
        }
    };
    for (const KnownCard &card : std::as_const(m_cards)) {
        if (card.network == network) {
            add(card.text, card.vm, card.nic);
        }
    }
    if (!current.vm.isNull() && chosenRow == 0) {
        add(i18nc("@item:inlistbox a network card that is gone", "A card that is not there (%1)", current.nic), current.vm, current.nic);
    }
    m_card->setCurrentIndex(chosenRow);
}

NetworkPort NetworkLinkEdit::port() const
{
    NetworkPort port;
    port.use = chosen<PortUse>(m_use);
    port.toGuest = m_toGuest;
    port.fromGuest = m_fromGuest;
    switch (port.use) {
    case PortUse::All:
        break;
    case PortUse::Vlan:
        port.vlan = m_vlan->value();
        break;
    case PortUse::Trunk: {
        // Text that is not a list stays as it is, and is refused with the reason when it is saved.
        const QString vlans = normalizedVlans(m_trunk->text().remove(u' '));
        port.trunk = vlans.isEmpty() ? m_trunk->text() : vlans;
        port.vlan = m_untagged->value();
        break;
    }
    case PortUse::Mirror:
        if (const QVariantList card = m_card->currentData().toList(); card.size() == 2) {
            port.mirror = {0, card.at(0).toUuid(), card.at(1).toString()};
        } else {
            port.mirror.vlan = m_vlan->value();
        }
        break;
    }
    return port;
}

void NetworkLinkEdit::setLink(const VmManager::NicLink &link)
{
    {
        const QSignalBlocker blocker(m_kind);
        m_kind->setCurrentIndex(m_kind->findData(static_cast<int>(link.backend)));
        const QSignalBlocker useBlocker(m_use);
        m_use->setCurrentIndex(m_use->findData(static_cast<int>(link.port.use)));
        const QSignalBlocker vlanBlocker(m_vlan);
        m_vlan->setValue(link.port.use == PortUse::Mirror ? link.port.mirror.vlan : link.port.vlan);
        const QSignalBlocker untaggedBlocker(m_untagged);
        m_untagged->setValue(link.port.use == PortUse::Trunk ? link.port.vlan : 0);
        m_trunk->setText(link.port.trunk);
        m_toGuest = link.port.toGuest;
        m_fromGuest = link.port.fromGuest;
    }
    fillNames(m_bridge, HostNetwork::bridges(), link.bridge);
    fillNames(m_network, m_known, link.network);
    fillNames(m_hostInterface, HostNetwork::tapInterfaces(), link.hostInterface);
    fillCards(link.port.mirror);
    showFields();
}

VmManager::NicLink NetworkLinkEdit::link() const
{
    VmManager::NicLink link;
    link.backend = chosen<NicBackend>(m_kind);
    if (link.backend == NicBackend::Bridge) {
        link.bridge = m_bridge->currentText().trimmed();
    } else if (link.backend == NicBackend::Internal) {
        link.network = m_network->currentText().trimmed();
        link.hostInterface = m_hostInterface->currentText().trimmed();
        link.port = port();
    }
    return link;
}

QComboBox *NetworkLinkEdit::kindList() const
{
    return m_kind;
}

void NetworkLinkEdit::edited()
{
    showFields();
    Q_EMIT changed();
}

void NetworkLinkEdit::showFields()
{
    const VmManager::NicLink now = link();
    const bool internal = now.backend == NicBackend::Internal;
    m_bridge->setVisible(now.backend == NicBackend::Bridge);
    m_network->setVisible(internal);
    m_hostLabel->setVisible(internal);
    m_hostInterface->setVisible(internal);
    m_portRow->setVisible(internal);
    const PortUse use = now.port.use;
    m_card->setVisible(use == PortUse::Mirror);
    m_vlan->setVisible(use == PortUse::Vlan || (use == PortUse::Mirror && now.port.mirror.vm.isNull()));
    m_trunk->setVisible(use == PortUse::Trunk);
    m_untaggedLabel->setVisible(use == PortUse::Trunk);
    m_untagged->setVisible(use == PortUse::Trunk);
    const bool isPerfect = m_toGuest == LinkQuality{} && m_fromGuest == LinkQuality{};
    m_quality->setText(isPerfect ? i18nc("@action:button", "Cable Quality…") : i18nc("@action:button", "Cable Quality (Bad)…"));

    QString note;
    bool allow = false;
    bool create = false;
    switch (now.backend) {
    case NicBackend::None:
        break;
    case NicBackend::Passt:
        note = i18n("The virtual machine reaches the network through this computer. Others reach it only through port forwards.");
        break;
    case NicBackend::Bridge:
        note = i18n("The virtual machine is directly in the network of this computer, like a computer of its own.");
        if (HostNetwork::bridges().isEmpty()) {
            note = i18n("This computer has no bridge yet. Make one in the network settings of the computer, with its network card in it.");
        } else if (!now.bridge.isEmpty() && !HostNetwork::isBridge(now.bridge)) {
            note = i18n("This computer has no bridge named %1.", now.bridge);
        } else if (!now.bridge.isEmpty() && HostNetwork::isAllowed(now.bridge) == false) {
            note = i18n("Virtual machines may not use this bridge yet. Allowing it is needed once, with the password of an administrator.");
            allow = true;
        }
        break;
    case NicBackend::Internal:
        note = use == PortUse::Mirror
            ? i18n("The card gets a copy of that traffic, for a program such as Wireshark in the guest. What the guest sends goes nowhere.")
            : i18n("All cards with this network name are connected to each other. There is no DHCP server and no way out, unless one of the virtual machines provides it.");
        if (!now.hostInterface.isEmpty() && isInterfaceName(now.hostInterface) && !HostNetwork::isOwnTap(now.hostInterface)) {
            create = !HostNetwork::exists(now.hostInterface);
            note = create ? i18n("This computer has no interface %1 yet. It is made once, by NetworkManager, and stays until you remove it there.", now.hostInterface)
                          : i18n("%1 is not a TAP interface that belongs to you. Choose another name.", now.hostInterface);
        }
        break;
    }
    if (create && m_address->text().isEmpty()) {
        m_address->setText(HostNetwork::freeAddress());
    }
    m_note->setText(note);
    m_note->setVisible(!note.isEmpty());
    m_addressLabel->setVisible(create);
    m_address->setVisible(create);
    m_prepare->setVisible(allow || create);
    m_prepare->setEnabled(!m_preparing);
    m_prepare->setText(create ? i18nc("@action:button", "Create Interface") : i18nc("@action:button", "Allow This Bridge…"));
    m_prepare->setIcon(QIcon::fromTheme(create ? u"list-add"_s : u"dialog-password"_s));
}

void NetworkLinkEdit::prepareHost()
{
    m_preparing = true;
    showFields();
    runInBackground(
        this,
        [now = link(), address = m_address->text().trimmed()] {
            return now.backend == NicBackend::Bridge ? HostSetup::allowBridge(now.bridge) : HostSetup::createHostInterface(now.hostInterface, address);
        },
        [this](const Status &done) {
            m_preparing = false;
            const VmManager::NicLink now = link();
            fillNames(m_bridge, HostNetwork::bridges(), m_bridge->currentText());
            fillNames(m_hostInterface, HostNetwork::tapInterfaces(), now.hostInterface);
            showFields();
            if (!done) {
                Messages::showError(this, done.error());
            }
        });
}

} // namespace PlasmaVm
