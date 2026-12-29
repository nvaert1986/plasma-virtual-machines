// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "util/result.h"

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

QString Error::fullText() const
{
    QString text = message;
    for (const QString &line : details) {
        text += u"\n  "_s + line;
    }
    return text;
}

} // namespace PlasmaVm
