// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "display/filetransfer.h"

#include "display/guestagent.h"

#include <KLocalizedString>

#include <QFileInfo>

#include <algorithm>
#include <utility>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

/// How much longer after the last part of a file.
constexpr int LastFactor = 10;

QString nameOf(const QString &file)
{
    return QFileInfo(file).fileName();
}

QString reasonOf(AgentProtocol::FileResult result, const QString &name)
{
    using AgentProtocol::FileResult;
    switch (result) {
    case FileResult::NotEnoughSpace:
        return i18n("The guest has not enough free space for %1.", name);
    case FileResult::SessionLocked:
        return i18n("The guest does not take files while its screen is locked. Unlock it, and try again.");
    case FileResult::NoSession:
        return i18n("Nobody is logged in on the guest, so it has no place for files.");
    case FileResult::Disabled:
        return i18n("The guest does not take files. That is switched off in the settings of its agent, or the user there has no folder for downloads.");
    case FileResult::Cancelled:
        return i18n("The guest refused %1, or stopped receiving it.", name);
    case FileResult::Error:
    case FileResult::CanSendData:
    case FileResult::Success:
        break;
    }
    return i18n("The guest could not save %1.", name);
}

} // namespace

Result<qint64> FileTransfer::check(const QStringList &files)
{
    qint64 total = 0;
    for (const QString &file : files) {
        const QFileInfo info(file);
        if (info.isDir()) {
            return fail(
                ErrorCode::Usage,
                i18n("%1 is a folder. Only files can be sent. Pack it in an archive first, or share the folder with the virtual machine.", info.fileName()));
        }
        // Something like a pipe could block the application for ever.
        if (!info.isFile() || !info.isReadable()) {
            return fail(ErrorCode::Io, i18n("%1 cannot be read.", info.fileName()));
        }
        total += info.size();
    }
    return total;
}

FileTransfer::FileTransfer(std::shared_ptr<GuestAgent> agent, QStringList files, qint64 total, QObject *parent)
    : QObject(parent)
    , m_agent(std::move(agent))
    , m_files(std::move(files))
    , m_total(total)
{
    m_patience.setSingleShot(true);
    connect(&m_patience, &QTimer::timeout, this, [this] {
        end(fail(ErrorCode::Timeout, i18n("The guest does not answer any more. The file was not sent completely.")), true);
    });
    connect(m_agent.get(), &GuestAgent::fileStatus, this, &FileTransfer::onStatus);
    // Not at once, because the agent says it while it is sending.
    connect(m_agent.get(), &GuestAgent::drained, this, &FileTransfer::sendMore, Qt::QueuedConnection);
    connect(m_agent.get(), &GuestAgent::readyChanged, this, [this] {
        end(fail(ErrorCode::Failure, i18n("The desktop agent of the guest stopped. The file was not sent completely.")), false);
    });
}

FileTransfer::~FileTransfer()
{
    if (!m_ended && m_id != 0) {
        m_agent->cancelFile(m_id);
    }
}

void FileTransfer::setPatience(int milliseconds)
{
    m_patienceMs = milliseconds;
}

void FileTransfer::start()
{
    next();
}

void FileTransfer::cancel()
{
    end(fail(ErrorCode::Cancelled, i18n("Sending was stopped.")), true);
}

void FileTransfer::next()
{
    m_before += m_size;
    m_size = 0;
    m_sent = 0;
    m_id = 0;
    m_sending = false;
    m_file.close();
    ++m_index;
    if (m_index >= m_files.size()) {
        end({}, false);
        return;
    }
    const QString &path = m_files.at(m_index);
    m_file.setFileName(path);
    // It may have changed since the question.
    if (!QFileInfo(path).isFile() || !m_file.open(QIODevice::ReadOnly)) {
        end(fail(ErrorCode::Io, i18n("%1 cannot be read.", nameOf(path))), false);
        return;
    }
    m_size = m_file.size();
    m_id = m_agent->startFile(nameOf(path), m_size);
    m_patience.start(m_patienceMs);
    report();
}

void FileTransfer::onStatus(quint32 id, AgentProtocol::FileResult result)
{
    if (m_ended || m_id == 0 || id != m_id) {
        return;
    }
    if (result == AgentProtocol::FileResult::CanSendData) {
        if (!std::exchange(m_sending, true)) {
            m_patience.start(m_patienceMs);
            if (m_size == 0) {
                // The agent looks whether it has everything when data comes.
                m_agent->sendFileData(m_id, {});
            } else {
                sendMore();
            }
        }
        return;
    }
    if (result == AgentProtocol::FileResult::Success && m_sending && m_sent == m_size) {
        next();
        return;
    }
    end(fail(ErrorCode::Failure, reasonOf(result, nameOf(m_files.at(m_index)))), false);
}

void FileTransfer::sendMore()
{
    if (m_ended || !m_sending) {
        return;
    }
    // Something was taken, by this file or by the clipboard, which uses the same way.
    m_patience.start(m_patienceMs);
    if (m_agent->waiting() > 0) {
        report();
        return;
    }
    if (m_sent == m_size) {
        // The guest can still have to write much of it to a slow disk.
        m_patience.start(m_patienceMs * LastFactor);
        report();
        return;
    }
    const QByteArray data = m_file.read(std::min<qint64>(AgentProtocol::MaxFilePart, m_size - m_sent));
    if (data.isEmpty()) {
        end(fail(ErrorCode::Io, i18n("%1 became smaller, or cannot be read any more.", nameOf(m_file.fileName()))), true);
        return;
    }
    m_sent += data.size();
    m_agent->sendFileData(m_id, data);
    report();
}

void FileTransfer::report()
{
    const qint64 done = m_before + m_sent;
    // The last percent is for the answer of the guest.
    const int percent = m_total <= 0 ? 0 : static_cast<int>(std::clamp<qint64>(done * 100 / m_total, 0, 99));
    Q_EMIT progressed(percent, nameOf(m_files.at(m_index)));
}

void FileTransfer::end(const Status &status, bool tell)
{
    if (std::exchange(m_ended, true)) {
        return;
    }
    m_patience.stop();
    m_file.close();
    if (tell && m_id != 0) {
        m_agent->cancelFile(m_id);
    }
    Q_EMIT finished(status);
}

} // namespace PlasmaVm
