// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "screenbar.h"

#include "inputcapture.h"

#include <KLocalizedString>

#include <QActionGroup>
#include <QIcon>
#include <QLabel>
#include <QMenu>
#include <QSignalBlocker>
#include <QToolButton>

#include <algorithm>
#include <ranges>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

QList<KeyCombination> keyCombinations()
{
    // Linux key codes, see linux/input-event-codes.h.
    constexpr uint Tab = 15;
    constexpr uint Ctrl = 29;
    constexpr uint Alt = 56;
    constexpr uint F1 = 59;
    constexpr uint Print = 99;
    constexpr uint Delete = 111;
    constexpr uint Meta = 125;
    QList<KeyCombination> result{{u"keys_ctrl_alt_delete"_s, i18nc("@action keys to send", "Ctrl+Alt+Delete"), {Ctrl, Alt, Delete}}};
    for (uint number = 1; number <= 7; ++number) {
        result.append({u"keys_ctrl_alt_f%1"_s.arg(number),
                       i18nc("@action keys to send, %1 is a number", "Ctrl+Alt+F%1", number),
                       {Ctrl, Alt, F1 + number - 1},
                       number == 1});
    }
    result.append({u"keys_alt_tab"_s, i18nc("@action keys to send", "Alt+Tab"), {Alt, Tab}, true});
    result.append({u"keys_meta"_s, i18nc("@action a key to send", "Meta"), {Meta}});
    result.append({u"keys_print"_s, i18nc("@action a key to send", "Print Screen"), {Print}});
    return result;
}

namespace
{

template<typename Choice>
void addChoice(QActionGroup *group, Choice choice, const QString &text, const QString &explanation)
{
    auto *action = new QAction(text, group);
    action->setCheckable(true);
    action->setData(static_cast<int>(choice));
    action->setToolTip(explanation);
}

void showChoice(QActionGroup *actions, int choice)
{
    const QList<QAction *> all = actions->actions();
    for (QAction *action : all) {
        if (action->data().toInt() == choice) {
            action->setChecked(true);
        }
    }
}

} // namespace

QActionGroup *makeScalingActions(QObject *parent, std::function<void(Scaling)> chosen)
{
    auto *group = new QActionGroup(parent);
    const auto add = [group](Scaling scaling, const QString &text, const QString &explanation) {
        addChoice(group, scaling, text, explanation);
    };
    add(Scaling::ShrinkToFit, i18nc("@option:radio scaling", "Shrink to Fit"), i18nc("@info:tooltip", "Smaller when the window is too small, never larger"));
    add(Scaling::Fit, i18nc("@option:radio scaling", "Fit"), i18nc("@info:tooltip", "As large as the window allows"));
    add(Scaling::WholeSteps,
        i18nc("@option:radio scaling", "Whole Steps"),
        i18nc("@info:tooltip", "Two, three or more times as large, and sharp: good for old systems"));
    add(Scaling::RealSize, i18nc("@option:radio scaling", "Real Size"), i18nc("@info:tooltip", "One pixel of the guest is one pixel of the monitor"));
    group->actions().constFirst()->setChecked(true);
    QObject::connect(group, &QActionGroup::triggered, group, [chosen = std::move(chosen)](const QAction *action) {
        chosen(static_cast<Scaling>(action->data().toInt()));
    });
    return group;
}

void showScaling(QActionGroup *actions, Scaling scaling)
{
    showChoice(actions, static_cast<int>(scaling));
}

QActionGroup *makeClipboardActions(QObject *parent, std::function<void(ClipboardMode)> chosen)
{
    auto *group = new QActionGroup(parent);
    const auto add = [group](ClipboardMode mode, const QString &text, const QString &explanation) {
        addChoice(group, mode, text, explanation);
    };
    add(ClipboardMode::Off,
        i18nc("@option:radio clipboard", "Off"),
        i18nc("@info:tooltip", "The guest and this computer do not see what is copied on the other side"));
    add(ClipboardMode::Both,
        i18nc("@option:radio clipboard", "Both Directions"),
        i18nc("@info:tooltip",
              "Copied text goes both ways while the screen of the guest has the keyboard. Programs in the guest can then read what you copied here."));
    add(ClipboardMode::IntoGuest,
        i18nc("@option:radio clipboard", "Only into the Guest"),
        i18nc("@info:tooltip", "What you copy here can be pasted in the guest"));
    add(ClipboardMode::OutOfGuest,
        i18nc("@option:radio clipboard", "Only out of the Guest"),
        i18nc("@info:tooltip", "What you copy in the guest can be pasted here"));
    group->actions().constFirst()->setChecked(true);
    QObject::connect(group, &QActionGroup::triggered, group, [chosen = std::move(chosen)](const QAction *action) {
        chosen(static_cast<ClipboardMode>(action->data().toInt()));
    });
    return group;
}

void showClipboard(QActionGroup *actions, ClipboardMode mode)
{
    showChoice(actions, static_cast<int>(mode));
}

QAction *makeFollowAction(QObject *parent)
{
    auto *action = new QAction(QIcon::fromTheme(u"zoom-fit-best"_s), i18nc("@option:check", "Guest Follows the Window"), parent);
    action->setObjectName("followwindow"_L1);
    action->setCheckable(true);
    action->setToolTip(i18nc("@info:tooltip", "The guest uses the size of the window as its resolution, when its drivers can do that"));
    return action;
}

QAction *makeMuteAction(QObject *parent)
{
    auto *action = new QAction(i18nc("@option:check the sound of a virtual machine", "Mute"), parent);
    action->setObjectName("mute"_L1);
    action->setCheckable(true);
    showMuted(action, false, false);
    return action;
}

void showMuted(QAction *action, bool available, bool muted)
{
    action->setEnabled(available);
    action->setChecked(muted);
    action->setIcon(QIcon::fromTheme(muted ? u"audio-volume-muted"_s : u"audio-volume-high"_s));
    action->setToolTip(available ? i18nc("@info:tooltip", "Switch the sound of this virtual machine off or on")
                                 : i18nc("@info:tooltip", "The virtual machine is not running, or its sound is not played on this computer"));
}

ScreenBar::ScreenBar(QWidget *parent, int console)
    : QToolBar(parent)
    , m_name(new QLabel(this))
{
    setObjectName("screenbar"_L1);
    setMovable(false);
    setFloatable(false);
    setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    // In full screen it lies on the picture of the guest.
    setAutoFillBackground(true);
    m_name->setTextFormat(Qt::PlainText);
    m_name->setMargin(6);
    addWidget(m_name);
    addSeparator();

    auto *keys = new QMenu(this);
    const QList<KeyCombination> combinations = keyCombinations();
    for (const KeyCombination &combination : combinations) {
        if (combination.newPart) {
            keys->addSeparator();
        }
        connect(keys->addAction(combination.text), &QAction::triggered, this, [this, codes = combination.codes] {
            Q_EMIT combinationChosen(codes);
        });
    }
    keys->addSeparator();
    connect(keys->addAction(i18nc("@action:inmenu", "Type Text…")), &QAction::triggered, this, &ScreenBar::typeTextChosen);
    m_keys = addMenu(u"input-keyboard"_s, i18nc("@action", "Send Keys"), keys);

    auto *view = new QMenu(this);
    view->setToolTipsVisible(true);
    m_scaling = makeScalingActions(this, [this](Scaling scaling) {
        Q_EMIT scalingChosen(scaling);
    });
    view->addActions(m_scaling->actions());
    view->addSeparator();
    m_shortcuts = view->addAction(i18nc("@option:check", "System Shortcuts to the Guest"));
    m_shortcuts->setObjectName("shortcutstoguest"_L1);
    m_shortcuts->setCheckable(true);
    m_shortcuts->setToolTip(i18nc("@info:tooltip", "Alt+Tab, Meta and the like work in the guest. In full screen they always do."));
    connect(m_shortcuts, &QAction::toggled, this, &ScreenBar::shortcutsToGuestChosen);
    m_follow = makeFollowAction(this);
    connect(m_follow, &QAction::triggered, this, &ScreenBar::followWindowChosen);
    view->addAction(m_follow);
    addMenu(u"zoom"_s, i18nc("@action", "View"), view);

    auto *clipboard = new QMenu(this);
    clipboard->setToolTipsVisible(true);
    m_clipboard = makeClipboardActions(this, [this](ClipboardMode mode) {
        Q_EMIT clipboardChosen(mode);
    });
    clipboard->addActions(m_clipboard->actions());
    addMenu(u"edit-paste"_s, i18nc("@action", "Clipboard"), clipboard);

    m_mute = makeMuteAction(this);
    connect(m_mute, &QAction::triggered, this, &ScreenBar::muteChosen);
    addAction(m_mute);
    m_shutDown = addAction(QIcon::fromTheme(u"system-shutdown"_s), i18nc("@action", "Shut Down"), this, &ScreenBar::shutDownRequested);
    m_shutDown->setObjectName("shutdown"_L1);
    addSeparator();
    m_fullScreen = addAction(QIcon::fromTheme(u"view-fullscreen"_s), QString(), this, &ScreenBar::fullScreenRequested);
    m_fullScreen->setObjectName("fullscreen"_L1);
    QAction *back = addAction(QIcon::fromTheme(u"window-close"_s),
                              console == 0 ? i18nc("@action", "To the Main Window") : i18nc("@action", "Unplug This Screen"),
                              this,
                              &ScreenBar::returnRequested);
    back->setObjectName("return"_L1);
    setFullScreen(false);
}

QAction *ScreenBar::addMenu(const QString &iconName, const QString &text, QMenu *menu)
{
    auto *button = new QToolButton(this);
    button->setIcon(QIcon::fromTheme(iconName));
    button->setText(text);
    button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    button->setPopupMode(QToolButton::InstantPopup);
    button->setMenu(menu);
    m_menus.append(menu);
    return addWidget(button);
}

void ScreenBar::setName(const QString &name)
{
    m_name->setText(name);
}

void ScreenBar::setRunning(bool running, bool picture)
{
    m_keys->setEnabled(picture);
    m_shutDown->setEnabled(running);
}

void ScreenBar::setScaling(Scaling scaling)
{
    showScaling(m_scaling, scaling);
}

void ScreenBar::setShortcutsToGuest(bool on)
{
    const QSignalBlocker blocker(m_shortcuts);
    m_shortcuts->setChecked(on);
}

void ScreenBar::setClipboard(ClipboardMode mode)
{
    showClipboard(m_clipboard, mode);
}

void ScreenBar::setFollowWindow(bool on)
{
    m_follow->setChecked(on);
}

void ScreenBar::setSound(bool available, bool muted)
{
    showMuted(m_mute, available, muted);
}

void ScreenBar::setFullScreen(bool on)
{
    m_fullScreen->setText(on ? i18nc("@action", "Leave Full Screen") : i18nc("@action", "Full Screen"));
    m_fullScreen->setIcon(QIcon::fromTheme(on ? u"view-restore"_s : u"view-fullscreen"_s));
    m_fullScreen->setToolTip(i18nc("@info:tooltip", "Ctrl+Alt+F"));
    // It would do nothing, so that the menu does not promise a choice.
    m_shortcuts->setEnabled(!on && InputCapture::canCaptureKeyboard());
}

bool ScreenBar::isMenuOpen() const
{
    return std::ranges::any_of(m_menus, &QMenu::isVisible);
}

} // namespace PlasmaVm
