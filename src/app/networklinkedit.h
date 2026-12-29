// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "manage/vmmanager.h"

#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

namespace PlasmaVm
{

/// What a card is connected to, in a few words.
[[nodiscard]] QString connectionText(const VmManager::NicLink &link);

/// Chooses what a network card is connected to, and tells what the computer still needs for it
/// (NET-10 to NET-25). The network of the computer changes only when the user presses a button for it.
class NetworkLinkEdit : public QWidget
{
    Q_OBJECT

public:
    explicit NetworkLinkEdit(QWidget *parent = nullptr);

    void setLink(const VmManager::NicLink &link);
    [[nodiscard]] VmManager::NicLink link() const;
    /// The first list, for a form that gives all its lists the same width.
    [[nodiscard]] QComboBox *kindList() const;

Q_SIGNALS:
    /// The user chose something else.
    void changed();

private:
    /// A card in an internal network, which a mirror port can copy.
    struct KnownCard {
        QString network;
        QString text;
        QUuid vm;
        QString nic;
    };
    /// What the virtual machines have now, for the names of networks and for the cards to choose from.
    void setKnownCards(const QList<KnownCard> &cards);
    void fillCards(const MirrorSource &current);
    [[nodiscard]] NetworkPort port() const;
    void editQuality();
    QWidget *makePortRow();
    void showFields();
    /// Does what the button offers, in the background: it can wait for a password.
    void prepareHost();
    void edited();

    QComboBox *m_kind = nullptr;
    QComboBox *m_bridge = nullptr;
    QComboBox *m_network = nullptr;
    QLabel *m_hostLabel = nullptr;
    QComboBox *m_hostInterface = nullptr;
    QWidget *m_portRow = nullptr;
    QComboBox *m_use = nullptr;
    QSpinBox *m_vlan = nullptr;
    QLineEdit *m_trunk = nullptr;
    QLabel *m_untaggedLabel = nullptr;
    QSpinBox *m_untagged = nullptr;
    QComboBox *m_card = nullptr;
    QPushButton *m_quality = nullptr;
    LinkQuality m_toGuest;
    LinkQuality m_fromGuest;
    QLabel *m_note = nullptr;
    QLabel *m_addressLabel = nullptr;
    QLineEdit *m_address = nullptr;
    QPushButton *m_prepare = nullptr;
    bool m_preparing = false;
    QStringList m_known;
    QList<KnownCard> m_cards;
};

} // namespace PlasmaVm
