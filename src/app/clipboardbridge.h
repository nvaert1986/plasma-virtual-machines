// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "screenpreferences.h"

#include <QObject>
#include <QString>

#include <memory>
#include <optional>

class KSystemClipboard;

namespace PlasmaVm
{

class GuestAgent;

/// Connects the clipboard of the desktop with the one of a guest (CLP-1 to CLP-8), for text and
/// pictures (USE-6).
///
/// A guest sees nothing unless one of its screens has the keyboard, and gives nothing at other times.
class ClipboardBridge : public QObject
{
    Q_OBJECT

public:
    explicit ClipboardBridge(std::shared_ptr<GuestAgent> agent, QObject *parent = nullptr);
    ~ClipboardBridge() override;

    /// All screens of a VM have the same one.
    [[nodiscard]] static std::shared_ptr<ClipboardBridge> shared(const std::shared_ptr<GuestAgent> &agent);

    void setMode(ClipboardMode mode);
    /// Whether @p screen has the keyboard.
    void setFocused(const QObject *screen, bool focused);

    [[nodiscard]] const std::shared_ptr<GuestAgent> &agent() const
    {
        return m_agent;
    }

Q_SIGNALS:
    /// Something that the user copied did not get to the other side, with the reason.
    void refused(const QString &reason);

private:
    void onHostChanged();
    void onGuestOffer(bool hasText, bool hasPicture);
    void onGuestText(const QString &text);
    void onGuestPicture(const QByteArray &png);
    [[nodiscard]] QByteArray pictureForGuest();
    void offer();
    [[nodiscard]] bool goesIn() const;
    [[nodiscard]] bool goesOut() const;

    std::shared_ptr<GuestAgent> m_agent;
    KSystemClipboard *m_clipboard;
    /// Only compared, never used.
    const QObject *m_focused = nullptr;
    ClipboardMode m_mode = ClipboardMode::Off;
    /// The last text that came from the guest: it is not offered back.
    std::optional<QString> m_fromGuest;
    /// Marks a picture on the clipboard that came from this guest, for the same reason.
    const QByteArray m_mark;
    /// The guest copied something after the last change on the desktop.
    bool m_guestIsNewer = false;
};

} // namespace PlasmaVm
