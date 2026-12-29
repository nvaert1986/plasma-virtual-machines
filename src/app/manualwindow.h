// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <QWidget>

class QListWidget;
class QTextBrowser;

namespace PlasmaVm
{

/// Shows the manual, which is part of the program (DOC-1).
class ManualWindow : public QWidget
{
    Q_OBJECT

public:
    explicit ManualWindow(QWidget *parent = nullptr);

    /// The names of the pages in the order of the contents.
    [[nodiscard]] static QStringList pages();
    /// @p name as in `docs/manual`, without the extension.
    void showPage(const QString &name);

private:
    QListWidget *m_contents;
    QTextBrowser *m_text;
};

} // namespace PlasmaVm
