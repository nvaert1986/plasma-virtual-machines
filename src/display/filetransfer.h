// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "display/agentprotocol.h"
#include "util/result.h"

#include <QFile>
#include <QObject>
#include <QStringList>
#include <QTimer>

#include <memory>

namespace PlasmaVm
{

class GuestAgent;

/// Sends files to a guest through its agent, one after another (USE-7). Nothing comes back this way.
///
/// The agent decides where they go: the folder for downloads or the desktop of the user in the guest.
class FileTransfer : public QObject
{
    Q_OBJECT

public:
    /// The size of all files together. Fails when one of them is no file, or cannot be read.
    [[nodiscard]] static Result<qint64> check(const QStringList &files);

    /// @p total is what check() said.
    FileTransfer(std::shared_ptr<GuestAgent> agent, QStringList files, qint64 total, QObject *parent = nullptr);
    ~FileTransfer() override;

    void start();
    /// The guest removes what it has of the present file. finished() follows.
    void cancel();
    /// How long the guest may do nothing at all.
    void setPatience(int milliseconds);

Q_SIGNALS:
    /// Of all files together. @p name is that of the present file.
    void progressed(int percent, const QString &name);
    /// Once. The error is ErrorCode::Cancelled after cancel().
    void finished(const PlasmaVm::Status &status);

private:
    void next();
    void sendMore();
    void onStatus(quint32 id, AgentProtocol::FileResult result);
    void report();
    /// Ends it, and tells the guest that no more of the present file comes when @p tell is set.
    void end(const Status &status, bool tell);

    std::shared_ptr<GuestAgent> m_agent;
    QStringList m_files;
    qint64 m_total;
    /// Of the files before the present one.
    qint64 m_before = 0;
    qsizetype m_index = -1;
    QFile m_file;
    quint32 m_id = 0;
    qint64 m_size = 0;
    qint64 m_sent = 0;
    bool m_sending = false;
    bool m_ended = false;
    QTimer m_patience;
    int m_patienceMs = 60'000;
};

} // namespace PlasmaVm
