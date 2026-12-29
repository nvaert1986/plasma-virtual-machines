// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "osselector.h"

#include "dropdown.h"

#include <KLocalizedString>

#include <QComboBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QSignalBlocker>

#include <algorithm>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

QIcon makerIcon(OsMaker maker)
{
    switch (maker) {
    case OsMaker::Microsoft:
        return QIcon(u":/plasma-virtual-machines/microsoft-windows.svg"_s);
    case OsMaker::Linux:
        return QIcon::fromTheme(u"preferences-system-linux"_s);
    case OsMaker::Bsd:
        return QIcon::fromTheme(u"utilities-terminal"_s);
    case OsMaker::Appliance:
        return QIcon::fromTheme(u"network-wired"_s);
    case OsMaker::Other:
        break;
    }
    return QIcon::fromTheme(u"applications-other"_s);
}

} // namespace

OsSelector::OsSelector(QWidget *parent)
    : QWidget(parent)
    , m_maker(new DropDown(this))
    , m_product(new DropDown(this))
    , m_release(new DropDown(this))
{
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins({});
    // The whole row, like the fields below it.
    layout->addWidget(m_maker);
    layout->addWidget(m_product, 2);
    layout->addWidget(m_release, 1);
    m_maker->setObjectName("maker"_L1);
    m_maker->setPlaceholderText(i18nc("@item:inlistbox no operating system chosen", "Not specified"));
    m_maker->setAccessibleName(i18nc("@label:listbox", "Kind of system"));
    m_product->setObjectName("product"_L1);
    m_product->setAccessibleName(i18nc("@label:listbox", "System"));
    // Wide enough for most names, so that the row does not jump.
    m_product->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_product->setMinimumContentsLength(26);
    m_release->setObjectName("version"_L1);
    m_release->setAccessibleName(i18nc("@label:listbox", "Version"));
    m_release->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_release->setMinimumContentsLength(16);
    setFocusProxy(m_maker);
    connect(m_maker, &QComboBox::currentIndexChanged, this, &OsSelector::chooseMaker);
    connect(m_product, &QComboBox::currentIndexChanged, this, &OsSelector::chooseProduct);
    connect(m_release, &QComboBox::currentIndexChanged, this, &OsSelector::chooseRelease);
    showCurrent();
}

void OsSelector::setEntries(const QList<OsEntry> &entries)
{
    m_entries = entries;
    showCurrent();
}

void OsSelector::setCurrentId(const QString &id)
{
    if (id == m_id) {
        return;
    }
    m_id = id;
    showCurrent();
    Q_EMIT currentChanged();
}

const OsEntry *OsSelector::currentEntry() const
{
    const auto found = std::ranges::find(m_entries, m_id, &OsEntry::id);
    return found == m_entries.cend() ? nullptr : &*found;
}

void OsSelector::showCurrent()
{
    QList<OsEntry> entries = m_entries;
    if (!m_id.isEmpty() && currentEntry() == nullptr) {
        OsEntry unknown;
        unknown.id = m_id;
        unknown.name = m_id;
        entries.append(unknown);
    }
    // Windows 1.0 to 3.1 is installed in MS-DOS and gets the same machine. Shown only where a
    // machine already has it.
    entries.removeIf([this](const OsEntry &entry) {
        return OsGroups::runsOnDos(entry) && entry.id != m_id;
    });
    m_groups = OsGroups::group(entries);

    const QSignalBlocker makerBlocker(m_maker);
    m_maker->clear();
    for (const OsGroup &group : std::as_const(m_groups)) {
        m_maker->addItem(makerIcon(group.maker), group.name);
    }
    m_maker->setCurrentIndex(-1);
    fillProducts();
    for (qsizetype maker = 0; maker < m_groups.size(); ++maker) {
        const QList<OsProduct> &products = m_groups.at(maker).products;
        for (qsizetype product = 0; product < products.size(); ++product) {
            const QList<OsRelease> &releases = products.at(product).releases;
            const auto found = std::ranges::find(releases, m_id, [](const OsRelease &release) {
                return release.entry.id;
            });
            if (found == releases.cend()) {
                continue;
            }
            m_maker->setCurrentIndex(static_cast<int>(maker));
            fillProducts();
            const QSignalBlocker productBlocker(m_product);
            m_product->setCurrentIndex(static_cast<int>(product));
            fillReleases();
            const QSignalBlocker releaseBlocker(m_release);
            m_release->setCurrentIndex(static_cast<int>(found - releases.cbegin()));
            return;
        }
    }
}

void OsSelector::chooseMaker(int index)
{
    fillProducts();
    if (index >= 0 && m_product->count() > 0) {
        // Windows is what most people look for there; elsewhere the general entry is last.
        const int windows = m_groups.at(index).maker == OsMaker::Microsoft ? m_product->findText(u"Microsoft Windows"_s) : -1;
        const QSignalBlocker blocker(m_product);
        m_product->setCurrentIndex(windows >= 0 ? windows : m_product->count() - 1);
    }
    fillReleases();
    takeCurrent();
}

void OsSelector::chooseProduct(int index)
{
    Q_UNUSED(index)
    fillReleases();
    takeCurrent();
}

void OsSelector::chooseRelease(int index)
{
    Q_UNUSED(index)
    takeCurrent();
}

void OsSelector::fillProducts()
{
    const QSignalBlocker blocker(m_product);
    m_product->clear();
    if (const int maker = m_maker->currentIndex(); maker >= 0) {
        for (const OsProduct &product : m_groups.at(maker).products) {
            m_product->addItem(product.name);
        }
    }
    m_product->setCurrentIndex(-1);
    m_product->setEnabled(m_product->count() > 0);
    fillReleases();
}

void OsSelector::fillReleases()
{
    const QSignalBlocker blocker(m_release);
    m_release->clear();
    bool hasVersions = false;
    if (const int product = m_product->currentIndex(); product >= 0) {
        for (const OsRelease &release : m_groups.at(m_maker->currentIndex()).products.at(product).releases) {
            m_release->addItem(release.label);
            hasVersions = hasVersions || !release.label.isEmpty();
        }
    }
    m_release->setCurrentIndex(m_release->count() > 0 ? 0 : -1);
    m_release->setVisible(hasVersions);
}

void OsSelector::takeCurrent()
{
    QString id;
    if (m_maker->currentIndex() >= 0 && m_product->currentIndex() >= 0 && m_release->currentIndex() >= 0) {
        id = m_groups.at(m_maker->currentIndex()).products.at(m_product->currentIndex()).releases.at(m_release->currentIndex()).entry.id;
    }
    if (std::exchange(m_id, id) != id) {
        Q_EMIT currentChanged();
    }
}

} // namespace PlasmaVm
