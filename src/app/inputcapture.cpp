// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "inputcapture.h"

#include "qwayland-keyboard-shortcuts-inhibit-unstable-v1.h"
#include "qwayland-pointer-constraints-unstable-v1.h"
#include "qwayland-relative-pointer-unstable-v1.h"

#include <QGuiApplication>
#include <QWaylandClientExtensionTemplate>
#include <QWidget>
#include <QWindow>
#include <qpa/qplatformwindow_p.h>

#include <functional>
#include <utility>

namespace PlasmaVm
{

namespace
{

// The way Qt means these two classes to be used.
template<typename Protocol>
// NOLINTNEXTLINE(misc-multiple-inheritance)
class Manager : public QWaylandClientExtensionTemplate<Manager<Protocol>, &Protocol::destroy>, public Protocol
{
public:
    Manager()
        : QWaylandClientExtensionTemplate<Manager<Protocol>, &Protocol::destroy>(1)
    {
        this->initialize();
    }
};

using ShortcutsManager = Manager<QtWayland::zwp_keyboard_shortcuts_inhibit_manager_v1>;
using ConstraintsManager = Manager<QtWayland::zwp_pointer_constraints_v1>;
using RelativeManager = Manager<QtWayland::zwp_relative_pointer_manager_v1>;

QNativeInterface::QWaylandApplication *wayland()
{
    return qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
}

/// One for the application, made when it is first needed. Null when the compositor lacks it.
template<typename Kind>
Kind *manager()
{
    static Kind *instance = nullptr;
    if (instance == nullptr && wayland() != nullptr) {
        instance = new Kind;
        // Before the connection to the compositor ends.
        QObject::connect(qGuiApp, &QObject::destroyed, [] {
            delete std::exchange(instance, nullptr);
        });
    }
    return instance != nullptr && instance->isActive() ? instance : nullptr;
}

wl_surface *surfaceOf(const QWidget *widget)
{
    QWindow *window = widget->window()->windowHandle();
    auto *native = window != nullptr ? window->nativeInterface<QNativeInterface::Private::QWaylandWindow>() : nullptr;
    return native != nullptr ? native->surface() : nullptr;
}

class RelativePointer : public QtWayland::zwp_relative_pointer_v1
{
public:
    RelativePointer(::zwp_relative_pointer_v1 *object, std::function<void(const QPointF &)> moved)
        : QtWayland::zwp_relative_pointer_v1(object)
        , m_moved(std::move(moved))
    {
    }
    ~RelativePointer() override
    {
        destroy();
    }
    Q_DISABLE_COPY_MOVE(RelativePointer)

protected:
    void zwp_relative_pointer_v1_relative_motion(uint32_t timeHigh, uint32_t timeLow, wl_fixed_t x, wl_fixed_t y, wl_fixed_t plainX, wl_fixed_t plainY) override
    {
        Q_UNUSED(timeHigh)
        Q_UNUSED(timeLow)
        Q_UNUSED(x)
        Q_UNUSED(y)
        m_moved({wl_fixed_to_double(plainX), wl_fixed_to_double(plainY)});
    }

private:
    std::function<void(const QPointF &)> m_moved;
};

class Lock : public QtWayland::zwp_locked_pointer_v1
{
public:
    using QtWayland::zwp_locked_pointer_v1::zwp_locked_pointer_v1;
    ~Lock() override
    {
        destroy();
    }
    Q_DISABLE_COPY_MOVE(Lock)
};

class Inhibitor : public QtWayland::zwp_keyboard_shortcuts_inhibitor_v1
{
public:
    using QtWayland::zwp_keyboard_shortcuts_inhibitor_v1::zwp_keyboard_shortcuts_inhibitor_v1;
    ~Inhibitor() override
    {
        destroy();
    }
    Q_DISABLE_COPY_MOVE(Inhibitor)
};

} // namespace

struct InputCapture::Private {
    std::unique_ptr<Inhibitor> inhibitor;
    std::unique_ptr<Lock> lock;
    std::unique_ptr<RelativePointer> pointer;
};

InputCapture::InputCapture(QWidget *widget)
    : QObject(widget)
    , d(std::make_unique<Private>())
    , m_widget(widget)
{
}

InputCapture::~InputCapture() = default;

bool InputCapture::canCaptureKeyboard()
{
    return manager<ShortcutsManager>() != nullptr;
}

bool InputCapture::canCaptureMouse()
{
    return manager<ConstraintsManager>() != nullptr && manager<RelativeManager>() != nullptr;
}

void InputCapture::setKeyboard(bool captured)
{
    if (captured == hasKeyboard()) {
        return;
    }
    d->inhibitor.reset();
    auto *shortcuts = manager<ShortcutsManager>();
    wl_surface *surface = surfaceOf(m_widget);
    if (captured && shortcuts != nullptr && surface != nullptr && wayland()->seat() != nullptr) {
        connect(shortcuts, &QWaylandClientExtension::activeChanged, this, &InputCapture::onManagerChanged, Qt::UniqueConnection);
        d->inhibitor = std::make_unique<Inhibitor>(shortcuts->inhibit_shortcuts(surface, wayland()->seat()));
    }
}

bool InputCapture::hasKeyboard() const
{
    return d->inhibitor != nullptr;
}

void InputCapture::setMouse(bool captured)
{
    if (captured == hasMouse()) {
        return;
    }
    d->pointer.reset();
    d->lock.reset();
    auto *constraints = manager<ConstraintsManager>();
    auto *relative = manager<RelativeManager>();
    wl_surface *surface = surfaceOf(m_widget);
    wl_pointer *pointer = wayland() != nullptr ? wayland()->pointer() : nullptr;
    if (captured && constraints != nullptr && relative != nullptr && surface != nullptr && pointer != nullptr) {
        connect(constraints, &QWaylandClientExtension::activeChanged, this, &InputCapture::onManagerChanged, Qt::UniqueConnection);
        d->pointer = std::make_unique<RelativePointer>(relative->get_relative_pointer(pointer), [this](const QPointF &distance) {
            Q_EMIT moved(distance);
        });
        d->lock = std::make_unique<Lock>(constraints->lock_pointer(surface, pointer, nullptr, QtWayland::zwp_pointer_constraints_v1::lifetime_persistent));
    }
}

void InputCapture::onManagerChanged()
{
    // When KWin starts again, Qt connects the application to the new one. Everything of the old
    // connection has to go before that.
    setKeyboard(false);
    if (hasMouse()) {
        setMouse(false);
        Q_EMIT lost();
    }
}

bool InputCapture::hasMouse() const
{
    return d->lock != nullptr;
}

} // namespace PlasmaVm
