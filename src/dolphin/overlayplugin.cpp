// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "overlayplugin.h"

#include <QFileInfo>
#include <QUrl>

#include <algorithm>
#include <chrono>

using namespace Qt::StringLiterals;
using namespace std::chrono_literals;

namespace PlasmaVm
{

namespace
{

/// Several files change at once when a VM is made.
constexpr std::chrono::milliseconds Settle = 500ms;
/// Not more often than this, whatever happens in the folders.
constexpr std::chrono::milliseconds Between = 5s;
constexpr int PatienceMs = 30000;
constexpr qsizetype MaxWatched = 2000;

QStringList overlays(bool marked)
{
    return marked ? QStringList{u"emblem-plasma-virtual-machines"_s} : QStringList();
}

/// A folder that is not there yet is made in the nearest one that is.
QString nearest(const QString &path)
{
    QString folder = path;
    while (!folder.isEmpty() && folder != "/"_L1 && !QFileInfo::exists(folder)) {
        folder = QFileInfo(folder).path();
    }
    return folder;
}

} // namespace

Marks::Marks()
{
    m_soon.setSingleShot(true);
    connect(&m_soon, &QTimer::timeout, this, &Marks::ask);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, &Marks::askSoon);
}

bool Marks::isMarked(const QString &path)
{
    if (!m_lastAsked.isValid() && !m_asking) {
        ask();
    }
    return m_marked.contains(path);
}

void Marks::askSoon()
{
    if (m_asking) {
        m_askAgain = true;
        return;
    }
    if (!m_soon.isActive()) {
        const auto left = Between - std::chrono::milliseconds(m_lastAsked.isValid() ? m_lastAsked.elapsed() : Between.count());
        m_soon.start(std::max(Settle, left));
    }
}

void Marks::ask()
{
    m_lastAsked.start();
    if (Query::tool().isEmpty()) {
        return;
    }
    m_asking = true;
    m_askAgain = false;
    Query::ask(
        this,
        {u"image"_s, u"list"_s, u"--json"_s},
        [this](const Query::Answer &answer) {
            m_asking = false;
            // Without an answer the marks stay as they are.
            if (const std::optional<Query::Images> images = answer.ok ? Query::parseImages(answer.output) : std::nullopt) {
                take(*images);
            }
            if (m_askAgain) {
                askSoon();
            }
        },
        PatienceMs);
}

void Marks::take(const Query::Images &images)
{
    QSet<QString> marked;
    if (images.marks) {
        for (const Query::Image &image : images.images) {
            marked.unite(QSet<QString>(image.paths.cbegin(), image.paths.cend()));
        }
        marked.unite(QSet<QString>(images.vmFolders.cbegin(), images.vmFolders.cend()));
    }
    const QSet<QString> before = std::exchange(m_marked, marked);
    const QSet<QString> gone = before - marked;
    for (const QString &path : gone) {
        Q_EMIT changed(path, false);
    }
    const QSet<QString> added = marked - before;
    for (const QString &path : added) {
        Q_EMIT changed(path, true);
    }

    QSet<QString> watched;
    for (const QString &path : images.watch) {
        if (watched.size() < MaxWatched) {
            watched.insert(nearest(path));
        }
    }
    const QStringList present = m_watcher.directories();
    const QSet<QString> old(present.cbegin(), present.cend());
    if (const QSet<QString> unwatched = old - watched; !unwatched.isEmpty()) {
        m_watcher.removePaths(unwatched.values());
    }
    if (const QSet<QString> fresh = watched - old; !fresh.isEmpty()) {
        m_watcher.addPaths(fresh.values());
    }
}

OverlayPlugin::OverlayPlugin(QObject *parent)
    : KOverlayIconPlugin(parent)
{
    // Every view of Dolphin makes a plugin; one list serves them all.
    static std::weak_ptr<Marks> shared;
    m_marks = shared.lock();
    if (!m_marks) {
        m_marks = std::make_shared<Marks>();
        shared = m_marks;
    }
    connect(m_marks.get(), &Marks::changed, this, [this](const QString &path, bool marked) {
        Q_EMIT overlaysChanged(QUrl::fromLocalFile(path), overlays(marked));
    });
}

QStringList OverlayPlugin::getOverlays(const QUrl &item)
{
    return item.isLocalFile() ? overlays(m_marks->isMarked(item.adjusted(QUrl::StripTrailingSlash).toLocalFile())) : QStringList();
}

} // namespace PlasmaVm
