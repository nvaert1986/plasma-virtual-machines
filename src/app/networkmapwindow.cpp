// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "networkmapwindow.h"

#include "config/vmstore.h"
#include "dropdown.h"
#include "lifecycle/capture.h"
#include "lifecycle/hotplug.h"
#include "lifecycle/vmmonitor.h"
#include "linkqualitydialog.h"
#include "manage/inventory.h"
#include "manage/vmmanager.h"
#include "messages.h"
#include "networklinkedit.h"
#include "networkmapview.h"
#include "profile/profile.h"
#include "util/background.h"
#include "vmlistmodel.h"
#include "wrappedlabel.h"

#include <KLocalizedString>
#include <KMessageWidget>

#include <QAction>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QMenu>
#include <QPushButton>
#include <QSaveFile>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTabWidget>
#include <QToolBar>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr int VmRole = Qt::UserRole;
constexpr int CardRole = Qt::UserRole + 1;
constexpr int SaveDelayMs = 400;
constexpr int LastVlan = 4094;

bool isCapturedNow(const VmEntry &entry, const QString &nic)
{
    return entry.status && std::ranges::any_of(entry.status->captures, [&nic](const Capture::State &capture) {
               return capture.nic == nic && capture.ended.isEmpty();
           });
}

bool isOn(const VmEntry &entry)
{
    return entry.status && entry.status->state != VmState::Stopped;
}

/// Not part of the drawing: one that cannot be read has no known networks, and a template never runs.
bool isShown(const VmEntry &entry)
{
    return entry.vm.usable() && !isTemplate(entry);
}

struct Outcome {
    Status saved;
    QStringList waiting;
};

} // namespace

NetworkMapWindow::NetworkMapWindow(const VmMonitor *monitor, QWidget *parent)
    : QWidget(parent, Qt::Window)
    , m_monitor(monitor)
    , m_message(new KMessageWidget(this))
    , m_tabs(new QTabWidget(this))
    , m_view(new NetworkMapView(this))
    , m_list(new QTreeWidget(this))
{
    setObjectName("networkmap"_L1);
    setWindowTitle(i18nc("@title:window", "Networks of the Virtual Machines"));
    setWindowIcon(QIcon::fromTheme(u"network-workgroup"_s));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *bar = new QToolBar(this);
    bar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    layout->addWidget(bar);
    const auto add = [this, bar](const QString &name, const QString &icon, const QString &text, auto &&slot) {
        QAction *action = bar->addAction(QIcon::fromTheme(icon), text);
        action->setObjectName(name);
        connect(action, &QAction::triggered, this, std::forward<decltype(slot)>(slot));
        return action;
    };
    QList<QAction *> forDrawing{
        add(u"mapin"_s,
            u"zoom-in"_s,
            i18nc("@action", "Zoom In"),
            [this] {
                m_view->zoom(1.2);
            }),
        add(u"mapout"_s,
            u"zoom-out"_s,
            i18nc("@action", "Zoom Out"),
            [this] {
                m_view->zoom(1 / 1.2);
            }),
        add(u"mapfit"_s,
            u"zoom-fit-best"_s,
            i18nc("@action", "Show All"),
            [this] {
                m_view->fit();
            }),
    };
    bar->addSeparator();
    forDrawing.append(add(u"maparrange"_s, u"distribute-graph"_s, i18nc("@action", "Arrange Again"), &NetworkMapWindow::arrangeAgain));
    add(u"mapsave"_s, u"document-save-as"_s, i18nc("@action", "Save as Picture…"), &NetworkMapWindow::savePicture);

    m_message->setWordWrap(true);
    m_message->hide();
    layout->addWidget(m_message);
    layout->addWidget(m_tabs, 1);
    m_tabs->setDocumentMode(true);

    auto *drawing = new QWidget(m_tabs);
    auto *column = new QVBoxLayout(drawing);
    column->setContentsMargins(0, 0, 0, 0);
    column->addWidget(m_view, 1);
    auto *hint =
        new WrappedLabel(i18n("Drag the round plug of a virtual machine to a network to connect it. Click a line with the right mouse button to unplug it."),
                         drawing);
    hint->setMargin(6);
    column->addWidget(hint);
    m_tabs->addTab(drawing, QIcon::fromTheme(u"distribute-graph"_s), i18nc("@title:tab", "Drawing"));

    m_list->setObjectName("maplist"_L1);
    m_list->setAccessibleName(i18nc("@label", "Network cards"));
    m_list->setHeaderLabels({i18nc("@title:column", "Virtual machine"),
                             i18nc("@title:column", "State"),
                             i18nc("@title:column a network card", "Card"),
                             i18nc("@title:column", "Connected to"),
                             i18nc("@title:column of a network card", "Cable")});
    m_list->setRootIsDecorated(false);
    m_list->setAlternatingRowColors(true);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tabs->addTab(m_list, QIcon::fromTheme(u"view-list-details"_s), i18nc("@title:tab", "List"));
    connect(m_tabs, &QTabWidget::currentChanged, this, [forDrawing](int page) {
        for (QAction *action : forDrawing) {
            action->setEnabled(page == 0);
        }
    });

    connect(m_list, &QTreeWidget::customContextMenuRequested, this, &NetworkMapWindow::listMenu);
    connect(m_view, &NetworkMapView::machineOpened, this, [this](const QUuid &vm) {
        if (const VmEntry *entry = find(vm)) {
            Q_EMIT openRequested(entry->vm.folder);
        }
    });
    const auto popup = [](QMenu *menu, const QPoint &position) {
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->popup(position);
    };
    connect(m_view, &NetworkMapView::machineMenuRequested, this, [this, popup](const QUuid &vm, const QPoint &position) {
        popup(machineMenu(vm), position);
    });
    connect(m_view, &NetworkMapView::cardMenuRequested, this, [this, popup](const QUuid &vm, const QString &nic, const QPoint &position) {
        popup(cardMenu(vm, nic), position);
    });
    connect(m_view, &NetworkMapView::connectRequested, this, &NetworkMapWindow::askConnect);
    m_saving.setSingleShot(true);
    m_saving.setInterval(SaveDelayMs);
    connect(&m_saving, &QTimer::timeout, this, &NetworkMapWindow::savePlaces);
    connect(m_view, &NetworkMapView::placesChanged, &m_saving, qOverload<>(&QTimer::start));
    // What changed while the user held something.
    connect(m_view, &NetworkMapView::letGo, this, [this] {
        refresh(false);
    });
    connect(m_monitor, &VmMonitor::changed, this, [this] {
        refresh(false);
    });

    if (Result<MapPlaces> places = MapPlaces::load()) {
        m_places = *std::move(places);
    } else {
        m_mayWrite = false;
        showProblem(i18n("The places in the drawing are not remembered. %1", places.error().fullText()), true);
    }
    resize(980, 680);
    refresh(true);
}

NetworkMapWindow::~NetworkMapWindow()
{
    if (m_saving.isActive()) {
        savePlaces();
    }
}

const VmEntry *NetworkMapWindow::find(const QUuid &vm) const
{
    const QList<VmEntry> &entries = m_monitor->snapshot().entries;
    const auto entry = std::ranges::find_if(entries, [&vm](const VmEntry &one) {
        return isShown(one) && one.vm.validConfig().uuid == vm;
    });
    return entry != entries.end() ? &*entry : nullptr;
}

const NicConfig *NetworkMapWindow::findCard(const QUuid &vm, const QString &nic) const
{
    const VmEntry *entry = find(vm);
    if (entry == nullptr) {
        return nullptr;
    }
    const QList<NicConfig> &nics = entry->vm.validConfig().nics;
    const auto card = std::ranges::find(nics, nic, &NicConfig::id);
    return card != nics.end() ? &*card : nullptr;
}

void NetworkMapWindow::showProblem(const QString &text, bool isError)
{
    m_message->setMessageType(isError ? KMessageWidget::Error : KMessageWidget::Information);
    m_message->setText(Messages::asRichText(text));
    m_message->animatedShow();
}

void NetworkMapWindow::refresh(bool alsoPlaces)
{
    QList<NetworkMap::Source> sources;
    QHash<QUuid, MapState> states;
    for (const VmEntry &entry : m_monitor->snapshot().entries) {
        if (!isShown(entry)) {
            continue;
        }
        const VmConfig &config = entry.vm.validConfig();
        sources.append(NetworkMap::Source{entry.vm.folder, &config});
        MapState state{.text = stateText(entry), .icon = stateIcon(entry), .isRunning = isOn(entry), .captured = {}};
        for (const NicConfig &nic : config.nics) {
            if (isCapturedNow(entry, nic.id)) {
                state.captured.append(nic.id);
            }
        }
        states.insert(config.uuid, state);
    }
    const NetworkMap map = NetworkMap::from(sources);
    if (!alsoPlaces) {
        // Those the user sees now go before those of the file.
        m_places.places.insert(m_view->places());
    }
    m_view->setMap(map, states, m_places.places);
    fillList(map);
}

void NetworkMapWindow::fillList(const NetworkMap &map)
{
    const QTreeWidgetItem *current = m_list->currentItem();
    const QUuid vm = current != nullptr ? current->data(0, VmRole).toUuid() : QUuid();
    const QString nic = current != nullptr ? current->data(0, CardRole).toString() : QString();
    m_list->clear();
    for (const NetworkMap::Machine &machine : map.machines) {
        const VmEntry *entry = find(machine.uuid);
        if (entry == nullptr) {
            continue;
        }
        const auto add = [&](const NicConfig *card) {
            QStringList texts{machine.name, stateText(*entry)};
            if (card != nullptr) {
                QStringList cable{card->cable ? i18nc("network card", "Plugged in") : i18nc("network card", "Unplugged")};
                if (isCapturedNow(*entry, card->id)) {
                    cable.append(i18nc("network card", "traffic is captured"));
                }
                texts << card->id << connectionText(VmManager::linkOf(*card)) << cable.join(u", "_s);
            } else {
                texts << i18nc("instead of a network card", "None");
            }
            auto *item = new QTreeWidgetItem(m_list, texts);
            item->setData(0, VmRole, machine.uuid);
            item->setData(0, CardRole, card != nullptr ? card->id : QString());
            if (machine.uuid == vm && item->data(0, CardRole).toString() == nic) {
                m_list->setCurrentItem(item);
            }
        };
        const QList<NicConfig> &nics = entry->vm.validConfig().nics;
        for (const NicConfig &card : nics) {
            add(&card);
        }
        if (nics.isEmpty()) {
            add(nullptr);
        }
    }
    for (int column = 0; column < m_list->columnCount(); ++column) {
        m_list->resizeColumnToContents(column);
    }
}

void NetworkMapWindow::savePlaces()
{
    m_saving.stop();
    // Without those of virtual machines and networks that are gone.
    m_places.places = m_view->places();
    if (!m_mayWrite) {
        return;
    }
    if (const Status saved = m_places.save(); !saved) {
        m_mayWrite = false;
        showProblem(i18n("The places in the drawing are not remembered. %1", saved.error().fullText()), true);
    }
}

void NetworkMapWindow::arrangeAgain()
{
    m_places.places.clear();
    refresh(true);
    m_view->fit();
    savePlaces();
}

void NetworkMapWindow::savePicture()
{
    auto *dialog = new QFileDialog(this, i18nc("@title:window", "Save as Picture"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setAcceptMode(QFileDialog::AcceptSave);
    dialog->setMimeTypeFilters({u"image/png"_s});
    dialog->setDefaultSuffix(u"png"_s);
    dialog->setDirectory(QStandardPaths::writableLocation(QStandardPaths::PicturesLocation));
    dialog->selectFile(i18nc("name of a file", "networks") + u".png"_s);
    connect(dialog, &QFileDialog::fileSelected, this, [this](const QString &file) {
        QSaveFile target(file);
        if (!target.open(QIODevice::WriteOnly) || !m_view->picture().save(&target, "PNG") || !target.commit()) {
            showProblem(i18n("Cannot write %1: %2", file, target.errorString()), true);
        }
    });
    dialog->open();
}

QMenu *NetworkMapWindow::machineMenu(const QUuid &vm)
{
    auto *menu = new QMenu(this);
    const VmEntry *entry = find(vm);
    if (entry == nullptr) {
        return menu;
    }
    const auto add = [&](const QString &name, const QString &icon, const QString &text, auto signal) {
        QAction *action = menu->addAction(QIcon::fromTheme(icon), text);
        action->setObjectName(name);
        connect(action, &QAction::triggered, this, [this, signal, folder = entry->vm.folder] {
            Q_EMIT(this->*signal)(folder);
        });
        return action;
    };
    add(u"mapopen"_s, u"window"_s, i18nc("@action:inmenu", "Open"), &NetworkMapWindow::openRequested);
    add(u"mapstart"_s, u"media-playback-start"_s, i18nc("@action:inmenu", "Start"), &NetworkMapWindow::startRequested)
        ->setEnabled(entry->status && entry->status->state == VmState::Stopped);
    menu->addSeparator();
    QMenu *connectTo = menu->addMenu(QIcon::fromTheme(u"network-connect"_s), i18nc("@action:inmenu", "Connect To"));
    connectTo->setObjectName("mapconnect"_L1);
    QList<NetworkMap::Source> sources;
    for (const VmEntry &one : m_monitor->snapshot().entries) {
        if (isShown(one)) {
            sources.append(NetworkMap::Source{one.vm.folder, &one.vm.validConfig()});
        }
    }
    const QList<NetworkMap::Network> networks = NetworkMap::from(sources).networks;
    for (const NetworkMap::Network &network : networks) {
        const QString text = network.kind == NetworkMap::Kind::Nat ? i18nc("network card", "NAT")
            : network.kind == NetworkMap::Kind::Bridge             ? i18nc("network card", "Bridge %1", network.name)
                                                                   : i18nc("network card", "Internal network %1", network.name);
        QAction *action = connectTo->addAction(QString(text).replace(u'&', u"&&"_s) + u"…"_s);
        action->setData(network.key);
        connect(action, &QAction::triggered, this, [this, vm, key = network.key] {
            askConnect(vm, key);
        });
    }
    connectTo->setEnabled(!networks.isEmpty());
    menu->addSeparator();
    add(u"mapsettings"_s, u"configure"_s, i18nc("@action:inmenu", "Settings…"), &NetworkMapWindow::settingsRequested);
    return menu;
}

QMenu *NetworkMapWindow::cardMenu(const QUuid &vm, const QString &nic)
{
    auto *menu = new QMenu(this);
    const VmEntry *entry = find(vm);
    const NicConfig *card = findCard(vm, nic);
    if (entry == nullptr || card == nullptr) {
        return menu;
    }
    const bool cable = card->cable;
    QAction *plug = menu->addAction(QIcon::fromTheme(cable ? u"network-disconnect"_s : u"network-connect"_s),
                                    cable ? i18nc("@action:inmenu of a network cable", "Unplug") : i18nc("@action:inmenu of a network cable", "Plug In"));
    plug->setObjectName("mapcable"_L1);
    connect(plug, &QAction::triggered, this, [this, vm, nic, cable] {
        change(vm, [nic, cable](VmConfig &config) -> Status {
            for (NicConfig &one : config.nics) {
                if (one.id == nic) {
                    one.cable = !cable;
                }
            }
            return {};
        });
    });
    QAction *quality = menu->addAction(QIcon::fromTheme(u"network-limited"_s), i18nc("@action:inmenu", "Bad Cable…"));
    quality->setObjectName("mapquality"_L1);
    quality->setEnabled(card->backend == NicBackend::Internal);
    connect(quality, &QAction::triggered, this, [this, vm, nic] {
        editQuality(vm, nic);
    });
    const bool captured = isCapturedNow(*entry, nic);
    QAction *capture = menu->addAction(QIcon::fromTheme(captured ? u"media-playback-stop"_s : u"media-record"_s),
                                       captured ? i18nc("@action:inmenu", "Stop Capturing") : i18nc("@action:inmenu", "Capture Traffic…"));
    capture->setObjectName("mapcapture"_L1);
    capture->setEnabled(isOn(*entry) && card->backend != NicBackend::None);
    connect(capture, &QAction::triggered, this, [this, folder = entry->vm.folder, nic, captured] {
        Q_EMIT captureRequested(folder, nic, !captured);
    });
    menu->addSeparator();
    QAction *settings = menu->addAction(QIcon::fromTheme(u"configure"_s), i18nc("@action:inmenu", "Settings…"));
    connect(settings, &QAction::triggered, this, [this, folder = entry->vm.folder] {
        Q_EMIT settingsRequested(folder);
    });
    return menu;
}

void NetworkMapWindow::listMenu(const QPoint &position)
{
    const QTreeWidgetItem *item = m_list->itemAt(position);
    if (item == nullptr) {
        return;
    }
    const QUuid vm = item->data(0, VmRole).toUuid();
    const QString nic = item->data(0, CardRole).toString();
    QMenu *menu = machineMenu(vm);
    if (!nic.isEmpty()) {
        QMenu *card = cardMenu(vm, nic);
        card->setTitle(i18nc("@title:menu %1 is a network card", "Card %1", nic));
        menu->insertMenu(menu->actions().value(0), card);
        connect(menu, &QObject::destroyed, card, &QObject::deleteLater);
    }
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->popup(m_list->viewport()->mapToGlobal(position));
}

void NetworkMapWindow::editQuality(const QUuid &vm, const QString &nic)
{
    const NicConfig *card = findCard(vm, nic);
    if (card == nullptr) {
        return;
    }
    auto *dialog = new LinkQualityDialog(card->port.toGuest, card->port.fromGuest, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &QDialog::accepted, this, [this, dialog, vm, nic] {
        change(vm, [nic, to = dialog->toGuest(), from = dialog->fromGuest()](VmConfig &config) -> Status {
            for (NicConfig &one : config.nics) {
                if (one.id == nic) {
                    one.port.toGuest = to;
                    one.port.fromGuest = from;
                }
            }
            return {};
        });
    });
    dialog->open();
}

void NetworkMapWindow::askConnect(const QUuid &vm, const QString &network)
{
    const VmEntry *entry = find(vm);
    QList<NetworkMap::Source> sources;
    for (const VmEntry &one : m_monitor->snapshot().entries) {
        if (isShown(one)) {
            sources.append(NetworkMap::Source{one.vm.folder, &one.vm.validConfig()});
        }
    }
    const QList<NetworkMap::Network> networks = NetworkMap::from(sources).networks;
    const auto target = std::ranges::find(networks, network, &NetworkMap::Network::key);
    if (entry == nullptr || target == networks.end()) {
        return;
    }
    const VmConfig &config = entry->vm.validConfig();
    VmManager::NicLink link;
    link.backend = target->kind == NetworkMap::Kind::Nat ? NicBackend::Passt
        : target->kind == NetworkMap::Kind::Bridge       ? NicBackend::Bridge
                                                         : NicBackend::Internal;
    (link.backend == NicBackend::Bridge ? link.bridge : link.network) = target->name;

    auto *dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName("mapask"_L1);
    dialog->setWindowTitle(i18nc("@title:window %1 is a virtual machine", "Connect %1", config.name));
    auto *layout = new QVBoxLayout(dialog);
    auto *question =
        new WrappedLabel(i18nc("%1 is a network, such as: Bridge br0", "Which card do you want to connect to this network: %1?", connectionText(link)), dialog);
    question->setTextFormat(Qt::PlainText);
    layout->addWidget(question);
    auto *form = new QFormLayout;
    layout->addLayout(form);
    auto *card = new DropDown(dialog);
    card->setObjectName("mapcard"_L1);
    for (const NicConfig &nic : config.nics) {
        card->addItem(i18nc("@item:inlistbox %1 is a network card, %2 its connection", "%1, now: %2", nic.id, connectionText(VmManager::linkOf(nic))), nic.id);
        // One that goes nowhere yet is what the user most likely means.
        if (nic.backend == NicBackend::None && card->currentIndex() == 0) {
            card->setCurrentIndex(card->count() - 1);
        }
    }
    if (config.nics.size() < Limits::MaxNics) {
        card->addItem(i18nc("@item:inlistbox", "A new card"), QString());
    }
    form->addRow(i18nc("@label:listbox a network card", "Card:"), card);
    auto *vlan = new QSpinBox(dialog);
    vlan->setObjectName("mapvlan"_L1);
    vlan->setRange(0, LastVlan);
    vlan->setSpecialValueText(i18nc("@item:valuesuffix no VLAN", "None, all traffic"));
    if (link.backend == NicBackend::Internal) {
        form->addRow(i18nc("@label:spinbox", "VLAN:"), vlan);
    } else {
        vlan->hide();
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
    buttons->button(QDialogButtonBox::Ok)->setText(i18nc("@action:button", "Connect"));
    buttons->button(QDialogButtonBox::Ok)->setIcon(QIcon::fromTheme(u"network-connect"_s));
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);

    QSet<QString> macs;
    for (const NetworkMap::Source &source : std::as_const(sources)) {
        for (const NicConfig &nic : source.config->nics) {
            macs.insert(nic.mac);
        }
    }
    connect(dialog, &QDialog::accepted, this, [this, vm, link, card, vlan, macs]() mutable {
        if (vlan->value() > 0) {
            link.port.use = PortUse::Vlan;
            link.port.vlan = vlan->value();
        }
        change(vm, [link, nic = card->currentData().toString(), macs](VmConfig &next) mutable -> Status {
            // This computer takes part in a network of one VM in one way only.
            const auto other = std::ranges::find_if(std::as_const(next.nics), [&](const NicConfig &one) {
                return one.id != nic && one.backend == NicBackend::Internal && link.backend == NicBackend::Internal && one.network == link.network;
            });
            if (other != next.nics.cend()) {
                link.hostInterface = other->hostInterface;
            }
            if (!nic.isEmpty()) {
                return VmManager::connectNic(next, nic, link);
            }
            const Result<NicModel> model = Profiles::nicModelFor(next);
            if (!model) {
                return fail(model.error());
            }
            const Result<QString> added = VmManager::addNic(next, link, *model, macs);
            return added ? Status() : fail(added.error());
        });
    });
    dialog->open();
}

void NetworkMapWindow::change(const QUuid &vm, Edit edit)
{
    const VmEntry *entry = find(vm);
    if (entry == nullptr) {
        return;
    }
    runInBackground(
        this,
        [vm = entry->vm, edit = std::move(edit)]() mutable {
            Outcome outcome;
            Result<VmConfig> config = VmStore::load(vm.folder);
            outcome.saved = config ? edit(*config) : fail(config.error());
            if (!outcome.saved) {
                return outcome;
            }
            outcome.saved = VmStore::save(vm.folder, *config);
            if (outcome.saved) {
                vm.config = *config;
                if (const Result<HotplugReport> report = Hotplug::apply(vm)) {
                    outcome.waiting = report->waiting;
                } else {
                    outcome.saved = fail(report.error());
                }
            }
            return outcome;
        },
        [this](const Outcome &outcome) {
            if (!outcome.saved) {
                showProblem(outcome.saved.error().fullText(), true);
            } else if (!outcome.waiting.isEmpty()) {
                showProblem(i18n("This takes effect at the next start of the virtual machine: %1", outcome.waiting.join(u' ')), false);
            } else {
                m_message->animatedHide();
            }
            Q_EMIT vmChanged();
        });
}

} // namespace PlasmaVm
