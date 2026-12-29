// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "unattended/windowsmedia.h"

#include "unattended/udfimage.h"

#include <KLocalizedString>

#include <QFile>
#include <QRegularExpression>
#include <QStringDecoder>
#include <QXmlStreamReader>
#include <QtEndian>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

constexpr qint64 WimHeaderBytes = 208;
/// The real ones are below 100 KB.
constexpr qint64 MaxDescriptionBytes = 16LL * 1024 * 1024;
constexpr qsizetype MaxEditions = 100;

/// Texts go to a list on the screen and into the answers for the installer.
bool isUsable(const QString &text)
{
    return !text.isEmpty() && text.size() <= 200 && std::ranges::all_of(text, [](QChar character) {
        return character.isPrint();
    });
}

void readVersion(QXmlStreamReader &xml, WindowsEdition &edition)
{
    while (xml.readNextStartElement()) {
        if (xml.name() == "BUILD"_L1) {
            edition.build = xml.readElementText(QXmlStreamReader::SkipChildElements).toInt();
        } else {
            xml.skipCurrentElement();
        }
    }
}

void readLanguages(QXmlStreamReader &xml, WindowsEdition &edition)
{
    while (xml.readNextStartElement()) {
        const bool isDefault = xml.name() == "DEFAULT"_L1;
        const QString language = xml.readElementText(QXmlStreamReader::SkipChildElements);
        if (isDefault || edition.language.isEmpty()) {
            edition.language = language;
        }
    }
}

void readWindows(QXmlStreamReader &xml, WindowsEdition &edition)
{
    constexpr int Amd64 = 9;
    while (xml.readNextStartElement()) {
        if (xml.name() == "ARCH"_L1) {
            edition.is64Bit = xml.readElementText(QXmlStreamReader::SkipChildElements).toInt() == Amd64;
        } else if (xml.name() == "INSTALLATIONTYPE"_L1) {
            edition.isServer = xml.readElementText(QXmlStreamReader::SkipChildElements).startsWith("Server"_L1);
        } else if (xml.name() == "VERSION"_L1) {
            readVersion(xml, edition);
        } else if (xml.name() == "LANGUAGES"_L1) {
            readLanguages(xml, edition);
        } else {
            xml.skipCurrentElement();
        }
    }
}

WindowsEdition readImage(QXmlStreamReader &xml)
{
    WindowsEdition edition;
    while (xml.readNextStartElement()) {
        if (xml.name() == "NAME"_L1) {
            edition.name = xml.readElementText(QXmlStreamReader::SkipChildElements);
        } else if (xml.name() == "DISPLAYNAME"_L1) {
            edition.displayName = xml.readElementText(QXmlStreamReader::SkipChildElements);
        } else if (xml.name() == "WINDOWS"_L1) {
            readWindows(xml, edition);
        } else {
            xml.skipCurrentElement();
        }
    }
    if (!isUsable(edition.displayName)) {
        edition.displayName = edition.name;
    }
    return edition;
}

} // namespace

bool WindowsEdition::isSupported() const
{
    constexpr int FirstWindows10 = 10240;
    constexpr int FirstServer2016 = 14393;
    return is64Bit && build >= (isServer ? FirstServer2016 : FirstWindows10);
}

Result<QList<WindowsEdition>> WindowsMedia::parseDescription(const QByteArray &data)
{
    QStringDecoder decoder(QStringDecoder::Utf16LE);
    const QString text = decoder(data);
    QXmlStreamReader xml(text);
    QList<WindowsEdition> editions;
    if (xml.readNextStartElement() && xml.name() == "WIM"_L1) {
        while (xml.readNextStartElement() && editions.size() < MaxEditions) {
            if (xml.name() != "IMAGE"_L1) {
                xml.skipCurrentElement();
                continue;
            }
            WindowsEdition edition = readImage(xml);
            static const QRegularExpression languageExpression(u"^[a-z]{2,3}(-[A-Za-z0-9]{2,8}){0,3}\\z"_s);
            if (!languageExpression.match(edition.language).hasMatch()) {
                edition.language.clear();
            }
            if (isUsable(edition.name)) {
                editions.append(edition);
            }
        }
    }
    if (xml.hasError() || editions.isEmpty()) {
        return fail(ErrorCode::Protocol, i18n("The list of editions in the ISO file cannot be read."));
    }
    return editions;
}

Result<QList<WindowsEdition>> WindowsMedia::read(QIODevice *device)
{
    const Result<UdfImage> image = UdfImage::open(device);
    if (!image) {
        return fail(image.error());
    }
    Result<UdfImage::File> file = image->find(u"sources/install.wim"_s);
    if (!file && file.error().code == ErrorCode::NotFound) {
        file = image->find(u"sources/install.esd"_s);
    }
    if (!file) {
        return fail(file.error());
    }
    const Result<QByteArray> header = image->read(*file, 0, WimHeaderBytes);
    if (!header || !header->startsWith(QByteArrayView("MSWIM\0\0\0", 8))) {
        return fail(ErrorCode::Protocol, i18n("The list of editions in the ISO file cannot be read."));
    }
    // Where the description is: seven bytes with its size and one with flags, then its place.
    const auto size = static_cast<qint64>(qFromLittleEndian<quint64>(header->constData() + 72) & 0xffffffffffffffULL);
    const auto offset = static_cast<qint64>(qFromLittleEndian<quint64>(header->constData() + 80));
    if (size > MaxDescriptionBytes) {
        return fail(ErrorCode::Protocol, i18n("The list of editions in the ISO file cannot be read."));
    }
    const Result<QByteArray> description = image->read(*file, offset, size);
    return description ? parseDescription(*description) : Result<QList<WindowsEdition>>(fail(description.error()));
}

Result<QList<WindowsEdition>> WindowsMedia::readIso(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return fail(ErrorCode::Io, i18n("Cannot open %1: %2", path, file.errorString()));
    }
    return read(&file);
}

} // namespace PlasmaVm
