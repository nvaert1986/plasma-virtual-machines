// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "manualwindow.h"

#include <KLocalizedString>

#include <QDesktopServices>
#include <QFile>
#include <QHBoxLayout>
#include <QIcon>
#include <QListWidget>
#include <QShortcut>
#include <QSplitter>
#include <QTextBlock>
#include <QTextBrowser>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

/// In the first language of the user that has the page, otherwise in English.
QString textOf(const QString &page)
{
    QStringList files;
    const QStringList languages = KLocalizedString::languages();
    for (const QString &language : languages) {
        if (language.startsWith("en"_L1)) {
            break;
        }
        files.append(u":/manual/"_s + language + u'/' + page + u".md"_s);
        files.append(u":/manual/"_s + language.section(u'_', 0, 0) + u'/' + page + u".md"_s);
    }
    files.append(u":/manual/"_s + page + u".md"_s);
    for (const QString &name : std::as_const(files)) {
        if (QFile file(name); file.open(QIODevice::ReadOnly)) {
            return QString::fromUtf8(file.readAll());
        }
    }
    return {};
}

/// The first heading of a page.
QString titleOf(const QString &text)
{
    const qsizetype start = text.indexOf("# "_L1);
    return start < 0 ? QString() : text.sliced(start + 2).section(u'\n', 0, 0).trimmed();
}

} // namespace

ManualWindow::ManualWindow(QWidget *parent)
    : QWidget(parent, Qt::Window)
{
    setObjectName("manual"_L1);
    setWindowTitle(i18nc("@title:window", "Manual of Virtual Machines"));
    setWindowIcon(QIcon::fromTheme(u"help-contents"_s));
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *splitter = new QSplitter(this);
    layout->addWidget(splitter);
    m_contents = new QListWidget(splitter);
    m_contents->setObjectName("contents"_L1);
    m_contents->setAccessibleName(i18nc("@label", "Contents"));
    m_text = new QTextBrowser(splitter);
    m_text->setObjectName("page"_L1);
    m_text->setAccessibleName(i18nc("@label", "Page of the manual"));
    m_text->setOpenLinks(false);
    m_text->document()->setDocumentMargin(16);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({230, 720});
    const QStringList names = pages();
    for (const QString &name : names) {
        auto *item = new QListWidgetItem(titleOf(textOf(name)), m_contents);
        item->setData(Qt::UserRole, name);
    }
    connect(m_contents, &QListWidget::currentItemChanged, this, [this](const QListWidgetItem *item) {
        if (item != nullptr) {
            m_text->setMarkdown(textOf(item->data(Qt::UserRole).toString()));
            for (QTextBlock block = m_text->document()->begin(); block.isValid(); block = block.next()) {
                // Lines of text that stand on each other are hard to read.
                QTextCursor cursor(block);
                QTextBlockFormat format = block.blockFormat();
                format.setLineHeight(130, QTextBlockFormat::ProportionalHeight);
                cursor.setBlockFormat(format);
            }
            m_text->moveCursor(QTextCursor::Start);
        }
    });
    connect(m_text, &QTextBrowser::anchorClicked, this, [this](const QUrl &link) {
        const QString target = link.toString();
        if (link.isRelative() && target.endsWith(".md"_L1)) {
            showPage(target.chopped(3));
        } else if (link.scheme() == "https"_L1) {
            QDesktopServices::openUrl(link);
        }
    });
    auto *close = new QShortcut(QKeySequence::Cancel, this);
    connect(close, &QShortcut::activated, this, &QWidget::close);
    m_contents->setCurrentRow(0);
    resize(980, 700);
}

QStringList ManualWindow::pages()
{
    return {u"index"_s,
            u"first-vm"_s,
            u"windows"_s,
            u"old-systems"_s,
            u"screen"_s,
            u"networks"_s,
            u"disks"_s,
            u"sharing"_s,
            u"cards"_s,
            u"dolphin"_s,
            u"snapshots"_s,
            u"copies"_s,
            u"advanced"_s,
            u"command-line"_s,
            u"problems"_s};
}

void ManualWindow::showPage(const QString &name)
{
    if (const qsizetype row = pages().indexOf(name); row >= 0) {
        m_contents->setCurrentRow(static_cast<int>(row));
    }
}

} // namespace PlasmaVm
