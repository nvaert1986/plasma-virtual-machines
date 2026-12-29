// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "clipboardbridge.h"

#include "display/guestagent.h"

#include <KLocalizedString>
#include <KSystemClipboard>

#include <QBuffer>
#include <QHash>
#include <QImage>
#include <QMimeData>
#include <QUuid>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr QLatin1StringView PngType("image/png");
/// Which guest a picture came from: a random number that only this application knows.
constexpr QLatin1StringView MarkType("application/x-plasma-vm-clipboard");

/// CLP-5: password managers mark what they copy like this, and Plasma keeps it out of its history.
bool isSecret(const QMimeData &data)
{
    return data.data(u"x-kde-passwordManagerHint"_s).trimmed() == "secret";
}

} // namespace

ClipboardBridge::ClipboardBridge(std::shared_ptr<GuestAgent> agent, QObject *parent)
    : QObject(parent)
    , m_agent(std::move(agent))
    , m_clipboard(KSystemClipboard::instance())
    , m_mark(QUuid::createUuid().toByteArray(QUuid::WithoutBraces))
{
    connect(m_clipboard, &KSystemClipboard::changed, this, [this](QClipboard::Mode mode) {
        if (mode == QClipboard::Clipboard) {
            onHostChanged();
        }
    });
    connect(m_agent.get(), &GuestAgent::readyChanged, this, [this] {
        // It starts with an empty clipboard.
        m_fromGuest.reset();
        m_guestIsNewer = false;
        offer();
    });
    connect(m_agent.get(), &GuestAgent::offered, this, &ClipboardBridge::onGuestOffer);
    connect(m_agent.get(), &GuestAgent::textReceived, this, &ClipboardBridge::onGuestText);
    connect(m_agent.get(), &GuestAgent::pictureReceived, this, &ClipboardBridge::onGuestPicture);
    connect(m_agent.get(), &GuestAgent::failed, this, [this] {
        if (goesOut()) {
            Q_EMIT refused(i18n("What you copied in the guest is not on the clipboard here: it is too large, or it cannot be read. Text can have 1 MiB, and a picture 32 MiB."));
        }
    });
}

ClipboardBridge::~ClipboardBridge()
{
    m_agent->withdraw();
}

std::shared_ptr<ClipboardBridge> ClipboardBridge::shared(const std::shared_ptr<GuestAgent> &agent)
{
    // A bridge keeps its agent, so an address is not used again while its bridge is there.
    static QHash<GuestAgent *, std::weak_ptr<ClipboardBridge>> all;
    all.removeIf([](const auto &entry) {
        return entry.value().expired();
    });
    std::shared_ptr<ClipboardBridge> bridge = all.value(agent.get()).lock();
    if (!bridge) {
        bridge = std::make_shared<ClipboardBridge>(agent);
        all.insert(agent.get(), bridge);
    }
    return bridge;
}

bool ClipboardBridge::goesIn() const
{
    return m_focused != nullptr && (m_mode == ClipboardMode::Both || m_mode == ClipboardMode::IntoGuest);
}

bool ClipboardBridge::goesOut() const
{
    return m_focused != nullptr && (m_mode == ClipboardMode::Both || m_mode == ClipboardMode::OutOfGuest);
}

void ClipboardBridge::setMode(ClipboardMode mode)
{
    if (m_mode != mode) {
        m_mode = mode;
        offer();
    }
}

void ClipboardBridge::setFocused(const QObject *screen, bool focused)
{
    if (focused == (m_focused == screen)) {
        return;
    }
    // One screen can get the keyboard before the other one has said that it lost it.
    if (focused || m_focused == screen) {
        m_focused = focused ? screen : nullptr;
        offer();
    }
}

void ClipboardBridge::onHostChanged()
{
    m_guestIsNewer = false;
    offer();
}

void ClipboardBridge::offer()
{
    if (!goesIn() || !m_agent->hasClipboard()) {
        m_agent->withdraw();
        return;
    }
    if (m_guestIsNewer) {
        return;
    }
    const QMimeData *data = m_clipboard->mimeData(QClipboard::Clipboard);
    if (data == nullptr || isSecret(*data)) {
        m_agent->withdraw();
        return;
    }
    // Asking for the picture itself takes time, so that waits until a program in the guest wants it.
    const bool hasPicture = data->hasFormat(PngType) || data->hasImage();
    const QString text = data->hasText() ? data->text() : QString();
    if ((!text.isEmpty() && m_fromGuest == text) || (hasPicture && data->data(MarkType) == m_mark)) {
        // The guest has it already.
        return;
    }
    m_fromGuest.reset();
    if (!m_agent->offer(text, hasPicture ? GuestAgent::PictureSource([this] {
                return pictureForGuest();
            })
                                         : GuestAgent::PictureSource())) {
        Q_EMIT refused(i18n("What you copied is larger than 1 MiB. It is not offered to the guest."));
    }
}

QByteArray ClipboardBridge::pictureForGuest()
{
    const QMimeData *data = m_clipboard->mimeData(QClipboard::Clipboard);
    if (!goesIn() || data == nullptr || isSecret(*data)) {
        return {};
    }
    QByteArray png = data->data(PngType);
    if (png.isEmpty()) {
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        qvariant_cast<QImage>(data->imageData()).save(&buffer, "PNG");
    }
    if (png.size() > AgentProtocol::MaxPicture) {
        Q_EMIT refused(i18n("The picture that you copied is larger than 32 MiB. The guest does not get it."));
        return {};
    }
    return png;
}

void ClipboardBridge::onGuestOffer(bool hasText, bool hasPicture)
{
    m_guestIsNewer = true;
    m_fromGuest.reset();
    if (!goesOut()) {
        return;
    }
    // A spreadsheet offers a picture of its cells beside their text.
    if (hasText) {
        m_agent->requestText();
    } else if (hasPicture) {
        m_agent->requestPicture();
    }
}

void ClipboardBridge::onGuestPicture(const QByteArray &png)
{
    if (!goesOut()) {
        return;
    }
    // As it came: the program that pastes it reads it, like a picture from a web page.
    auto *data = new QMimeData;
    data->setData(PngType, png);
    data->setData(MarkType, m_mark);
    m_clipboard->setMimeData(data, QClipboard::Clipboard);
}

void ClipboardBridge::onGuestText(const QString &text)
{
    // CLP-4: the user may have gone elsewhere before the answer came.
    if (!goesOut() || text.isEmpty()) {
        return;
    }
    m_fromGuest = text;
    auto *data = new QMimeData;
    data->setText(text);
    m_clipboard->setMimeData(data, QClipboard::Clipboard);
}

} // namespace PlasmaVm
