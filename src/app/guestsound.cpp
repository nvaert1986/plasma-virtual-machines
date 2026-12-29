// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "guestsound.h"

#include <QHash>
#include <QSocketNotifier>
#include <QTimer>

#include <pipewire/pipewire.h>
#include <spa/param/props.h>
#include <spa/pod/builder.h>
#include <spa/pod/iter.h>
#include <spa/utils/dict.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr int ReconnectMs = 5000;
constexpr auto NamePrefix = "plasma-vm."_L1;

struct FreeLoop {
    void operator()(pw_loop *loop) const
    {
        pw_loop_leave(loop);
        pw_loop_destroy(loop);
    }
};
struct FreeContext {
    void operator()(pw_context *context) const
    {
        pw_context_destroy(context);
    }
};

} // namespace

class GuestSound::Private
{
public:
    /// The stream of a VM.
    struct Node {
        Private *owner = nullptr;
        uint32_t id = 0;
        QUuid vm;
        bool known = false;
        bool muted = false;
        pw_proxy *proxy = nullptr;
        spa_hook listener = {};
    };

    explicit Private(GuestSound *owner)
        : q(owner)
    {
        m_retry.setSingleShot(true);
        QObject::connect(&m_retry, &QTimer::timeout, q, [this] {
            disconnectNow();
            connectNow();
        });
    }
    ~Private()
    {
        disconnectNow();
        m_notifier.reset();
        m_context.reset();
        m_loop.reset();
        if (m_started) {
            pw_deinit();
        }
    }
    Q_DISABLE_COPY_MOVE(Private)

    void start()
    {
        if (std::exchange(m_started, true)) {
            return;
        }
        pw_init(nullptr, nullptr);
        m_loop.reset(pw_loop_new(nullptr));
        if (!m_loop) {
            return;
        }
        // It only runs when the event loop of the application calls it.
        pw_loop_enter(m_loop.get());
        m_context.reset(pw_context_new(m_loop.get(), nullptr, 0));
        if (!m_context) {
            return;
        }
        m_notifier = std::make_unique<QSocketNotifier>(pw_loop_get_fd(m_loop.get()), QSocketNotifier::Read);
        QObject::connect(m_notifier.get(), &QSocketNotifier::activated, q, [this] {
            pw_loop_iterate(m_loop.get(), 0);
        });
        connectNow();
    }

    [[nodiscard]] const Node *find(const QUuid &vm) const
    {
        for (const std::unique_ptr<Node> &node : m_nodes) {
            if (node->vm == vm && node->known) {
                return node.get();
            }
        }
        return nullptr;
    }

    void setMuted(const QUuid &vm, bool muted)
    {
        m_wanted.insert(vm, muted);
        for (const std::unique_ptr<Node> &node : m_nodes) {
            if (node->vm == vm) {
                sendMuted(*node, muted);
            }
        }
    }

private:
    void connectNow()
    {
        m_core = pw_context_connect(m_context.get(), nullptr, 0);
        if (m_core == nullptr) {
            m_retry.start(ReconnectMs);
            return;
        }
        static constexpr pw_core_events CoreEvents = [] {
            pw_core_events events{};
            events.version = PW_VERSION_CORE_EVENTS;
            events.error = [](void *data, uint32_t id, int, int, const char *) {
                if (id == PW_ID_CORE) {
                    // Not from inside its own event.
                    static_cast<Private *>(data)->m_retry.start(ReconnectMs);
                }
            };
            return events;
        }();
        static constexpr pw_registry_events RegistryEvents = [] {
            pw_registry_events events{};
            events.version = PW_VERSION_REGISTRY_EVENTS;
            events.global = [](void *data, uint32_t id, uint32_t, const char *type, uint32_t, const spa_dict *properties) {
                static_cast<Private *>(data)->add(id, type, properties);
            };
            events.global_remove = [](void *data, uint32_t id) {
                static_cast<Private *>(data)->remove(id);
            };
            return events;
        }();
        m_coreListener = {};
        m_registryListener = {};
        pw_core_add_listener(m_core, &m_coreListener, &CoreEvents, this);
        m_registry = pw_core_get_registry(m_core, PW_VERSION_REGISTRY, 0);
        if (m_registry != nullptr) {
            pw_registry_add_listener(m_registry, &m_registryListener, &RegistryEvents, this);
        }
    }

    void disconnectNow()
    {
        while (!m_nodes.empty()) {
            remove(m_nodes.back()->id);
        }
        if (m_registry != nullptr) {
            spa_hook_remove(&m_registryListener);
            pw_proxy_destroy(reinterpret_cast<pw_proxy *>(std::exchange(m_registry, nullptr)));
        }
        if (m_core != nullptr) {
            spa_hook_remove(&m_coreListener);
            pw_core_disconnect(std::exchange(m_core, nullptr));
        }
    }

    void add(uint32_t id, const char *type, const spa_dict *properties)
    {
        if (properties == nullptr || std::strcmp(type, PW_TYPE_INTERFACE_Node) != 0) {
            return;
        }
        const char *mediaClass = spa_dict_lookup(properties, PW_KEY_MEDIA_CLASS);
        const QUuid vm = vmOf(QString::fromUtf8(spa_dict_lookup(properties, PW_KEY_NODE_NAME)));
        if (vm.isNull() || mediaClass == nullptr || std::strcmp(mediaClass, "Stream/Output/Audio") != 0) {
            return;
        }
        static constexpr pw_node_events NodeEvents = [] {
            pw_node_events events{};
            events.version = PW_VERSION_NODE_EVENTS;
            events.param = [](void *data, int, uint32_t param, uint32_t, uint32_t, const spa_pod *pod) {
                auto *node = static_cast<Node *>(data);
                if (param == SPA_PARAM_Props && pod != nullptr) {
                    node->owner->onProperties(*node, *pod);
                }
            };
            return events;
        }();
        auto node = std::make_unique<Node>();
        node->owner = this;
        node->id = id;
        node->vm = vm;
        node->proxy = static_cast<pw_proxy *>(pw_registry_bind(m_registry, id, type, PW_VERSION_NODE, 0));
        if (node->proxy == nullptr) {
            return;
        }
        auto *interface = reinterpret_cast<pw_node *>(node->proxy);
        pw_node_add_listener(interface, &node->listener, &NodeEvents, node.get());
        std::array<uint32_t, 1> parameters{SPA_PARAM_Props};
        pw_node_subscribe_params(interface, parameters.data(), parameters.size());
        m_nodes.push_back(std::move(node));
    }

    void remove(uint32_t id)
    {
        const auto found = std::ranges::find(m_nodes, id, &Node::id);
        if (found == m_nodes.end()) {
            return;
        }
        const std::unique_ptr<Node> node = std::move(*found);
        m_nodes.erase(found);
        spa_hook_remove(&node->listener);
        pw_proxy_destroy(node->proxy);
        Q_EMIT q->changed(node->vm);
    }

    void onProperties(Node &node, const spa_pod &properties)
    {
        const spa_pod_prop *property = spa_pod_find_prop(&properties, nullptr, SPA_PROP_mute);
        bool muted = false;
        if (property == nullptr || spa_pod_get_bool(&property->value, &muted) < 0) {
            return;
        }
        if (node.known && node.muted == muted) {
            return;
        }
        const bool first = !std::exchange(node.known, true);
        node.muted = muted;
        if (first) {
            // The sound card of a guest makes a new stream when its driver starts, for example.
            if (const auto wanted = m_wanted.constFind(node.vm); wanted != m_wanted.cend() && *wanted != muted) {
                sendMuted(node, *wanted);
            }
        } else if (m_wanted.contains(node.vm)) {
            // Somebody used the volume settings of the desktop.
            m_wanted.insert(node.vm, muted);
        }
        Q_EMIT q->changed(node.vm);
    }

    static void sendMuted(const Node &node, bool muted)
    {
        std::array<std::uint8_t, 256> buffer{};
        spa_pod_builder builder{};
        spa_pod_builder_init(&builder, buffer.data(), buffer.size());
        spa_pod_frame frame{};
        spa_pod_builder_push_object(&builder, &frame, SPA_TYPE_OBJECT_Props, SPA_PARAM_Props);
        spa_pod_builder_prop(&builder, SPA_PROP_mute, 0);
        spa_pod_builder_bool(&builder, muted);
        const auto *pod = static_cast<const spa_pod *>(spa_pod_builder_pop(&builder, &frame));
        pw_node_set_param(reinterpret_cast<pw_node *>(node.proxy), SPA_PARAM_Props, 0, pod);
    }

    GuestSound *q;
    std::unique_ptr<pw_loop, FreeLoop> m_loop;
    std::unique_ptr<pw_context, FreeContext> m_context;
    std::unique_ptr<QSocketNotifier> m_notifier;
    QTimer m_retry;
    pw_core *m_core = nullptr;
    pw_registry *m_registry = nullptr;
    spa_hook m_coreListener = {};
    spa_hook m_registryListener = {};
    /// The listeners have their addresses.
    std::vector<std::unique_ptr<Node>> m_nodes;
    /// What the user chose here, for streams that come later.
    QHash<QUuid, bool> m_wanted;
    bool m_started = false;
};

GuestSound::GuestSound(QObject *parent)
    : QObject(parent)
    , d(std::make_unique<Private>(this))
{
}

GuestSound::~GuestSound() = default;

void GuestSound::start()
{
    d->start();
}

bool GuestSound::isAvailable(const QUuid &vm) const
{
    return d->find(vm) != nullptr;
}

bool GuestSound::isMuted(const QUuid &vm) const
{
    const Private::Node *node = d->find(vm);
    return node != nullptr && node->muted;
}

void GuestSound::setMuted(const QUuid &vm, bool muted)
{
    d->setMuted(vm, muted);
}

QUuid GuestSound::vmOf(const QString &nodeName)
{
    return nodeName.startsWith(NamePrefix) ? QUuid::fromString(QStringView(nodeName).sliced(NamePrefix.size())) : QUuid();
}

} // namespace PlasmaVm
