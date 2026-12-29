// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "osinfo/oslist.h"

#include "osinfo/osgroups.h"
#include "profile/appliances.h"

#include "pvm_buildconfig.h"

#include <KLocalizedString>

#include <QFile>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>

#include <algorithm>
#include <memory>

#ifdef PVM_HAVE_LIBOSINFO
// The macros of GLib use old-style casts and more that our warning set rejects.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wpedantic"
// GLib marks its own functions as C and contains templates, so it must come first, outside
// the block. The libosinfo headers are plain C without such a mark.
#include <gio/gio.h>
extern "C" {
#include <osinfo/osinfo.h>
}
#endif

using namespace Qt::StringLiterals;

namespace PlasmaVm::OsList
{

namespace
{

constexpr qint64 MiB = 1024LL * 1024;
constexpr qint64 GiB = 1024 * MiB;
constexpr qint64 VolumeDescriptorBytes = 2048;

#ifdef PVM_HAVE_LIBOSINFO

struct ObjectDeleter {
    void operator()(gpointer object) const
    {
        g_object_unref(object);
    }
};
template<typename T>
using ObjectPtr = std::unique_ptr<T, ObjectDeleter>;

OsFamily familyOf(const QString &family)
{
    if (family == u"linux"_s) {
        return OsFamily::Linux;
    }
    if (family.endsWith(u"bsd"_s)) {
        return OsFamily::Bsd;
    }
    if (family.startsWith(u"win"_s)) {
        return OsFamily::Windows;
    }
    return OsFamily::Other;
}

struct Resources {
    qint64 memoryMiB = 0;
    int cpus = 0;
    qint64 diskBytes = 0;
};

Resources readResources(OsinfoResourcesList *list)
{
    Resources result;
    const int count = osinfo_list_get_length(OSINFO_LIST(list));
    for (int i = 0; i < count; ++i) {
        OsinfoResources *resources = OSINFO_RESOURCES(osinfo_list_get_nth(OSINFO_LIST(list), i));
        const QString architecture = QString::fromUtf8(osinfo_resources_get_architecture(resources));
        const bool exact = architecture == u"x86_64"_s;
        if (!exact && architecture != u"all"_s && architecture != u"i686"_s) {
            continue;
        }
        if (result.memoryMiB > 0 && !exact) {
            continue;
        }
        result.memoryMiB = std::max<qint64>(0, osinfo_resources_get_ram(resources) / MiB);
        result.cpus = std::max(0, osinfo_resources_get_n_cpus(resources));
        result.diskBytes = std::max<qint64>(0, osinfo_resources_get_storage(resources));
    }
    return result;
}

/// Many systems, most versions of Windows among them, only have a minimum in the database.
/// Twice that is a usable machine; the bare minimum is not.
void readResources(OsinfoOs *os, OsEntry &entry)
{
    const ObjectPtr<OsinfoResourcesList> recommendedList(osinfo_os_get_recommended_resources(os));
    const ObjectPtr<OsinfoResourcesList> minimumList(osinfo_os_get_minimum_resources(os));
    const Resources recommended = readResources(recommendedList.get());
    const Resources minimum = readResources(minimumList.get());
    entry.memoryMiB = recommended.memoryMiB > 0 ? recommended.memoryMiB : 2 * minimum.memoryMiB;
    entry.cpus = recommended.cpus > 0 ? recommended.cpus : minimum.cpus;
    entry.memoryIsRecommended = recommended.memoryMiB > 0;
    entry.diskIsRecommended = recommended.diskBytes > 0;
    entry.diskBytes = recommended.diskBytes > 0 ? recommended.diskBytes : 2 * minimum.diskBytes;
}

void readDevices(OsinfoOs *os, OsEntry &entry)
{
    const ObjectPtr<OsinfoDeviceList> list(osinfo_os_get_all_devices(os, nullptr));
    const int count = osinfo_list_get_length(OSINFO_LIST(list.get()));
    for (int i = 0; i < count; ++i) {
        OsinfoDevice *device = OSINFO_DEVICE(osinfo_list_get_nth(OSINFO_LIST(list.get()), i));
        const QString name = QString::fromUtf8(osinfo_device_get_name(device));
        entry.virtioVideo = entry.virtioVideo || name == u"virtio1.0-gpu"_s;
        entry.virtioDisk = entry.virtioDisk || name == u"virtio-block"_s || name == u"virtio1.0-block"_s;
    }
}

OsEntry toEntry(OsinfoOs *os)
{
    OsEntry entry;
    entry.id = QString::fromUtf8(osinfo_product_get_short_id(OSINFO_PRODUCT(os)));
    entry.name = QString::fromUtf8(osinfo_product_get_name(OSINFO_PRODUCT(os)));
    entry.vendor = QString::fromUtf8(osinfo_product_get_vendor(OSINFO_PRODUCT(os)));
    entry.distro = QString::fromUtf8(osinfo_os_get_distro(os));
    entry.version = QString::fromUtf8(osinfo_product_get_version(OSINFO_PRODUCT(os)));
    entry.family = familyOf(QString::fromUtf8(osinfo_os_get_family(os)));
    g_autoptr(GDate) released = osinfo_product_get_release_date(OSINFO_PRODUCT(os));
    if (released != nullptr) {
        entry.released = QDate(g_date_get_year(released), static_cast<int>(g_date_get_month(released)), g_date_get_day(released));
    }
    readResources(os, entry);
    readDevices(os, entry);
    return entry;
}

/// The loaded database. It lives as long as the program.
class Database
{
public:
    Database()
    {
        const ObjectPtr<OsinfoLoader> loader(osinfo_loader_new());
        // Problems with single files are not fatal; what could be read is used.
        g_autoptr(GError) error = nullptr;
        osinfo_loader_process_default_path(loader.get(), &error);
        OsinfoDb *db = osinfo_loader_get_db(loader.get());
        if (db == nullptr) {
            return;
        }
        m_db.reset(static_cast<OsinfoDb *>(g_object_ref(db)));
        static const QRegularExpression idExpression(u"^[a-z0-9][a-z0-9._-]{0,63}\\z"_s);
        const ObjectPtr<OsinfoOsList> list(osinfo_db_get_os_list(m_db.get()));
        const int count = osinfo_list_get_length(OSINFO_LIST(list.get()));
        for (int i = 0; i < count; ++i) {
            const OsEntry entry = toEntry(OSINFO_OS(osinfo_list_get_nth(OSINFO_LIST(list.get()), i)));
            if (idExpression.match(entry.id).hasMatch() && !entry.name.isEmpty()) {
                m_entries.append(entry);
            }
        }
    }

    [[nodiscard]] const QList<OsEntry> &entries() const
    {
        return m_entries;
    }

    [[nodiscard]] QString detect(const QString &isoPath) const
    {
        if (!m_db) {
            return {};
        }
        g_autoptr(GError) error = nullptr;
        const ObjectPtr<OsinfoMedia> media(osinfo_media_create_from_location(QFile::encodeName(isoPath).constData(), nullptr, &error));
        if (!media || osinfo_db_identify_media(m_db.get(), media.get()) == FALSE) {
            return {};
        }
        const ObjectPtr<OsinfoOs> os(osinfo_media_get_os(media.get()));
        return os ? QString::fromUtf8(osinfo_product_get_short_id(OSINFO_PRODUCT(os.get()))) : QString();
    }

private:
    ObjectPtr<OsinfoDb> m_db;
    QList<OsEntry> m_entries;
};

#pragma GCC diagnostic pop

#else

class Database
{
public:
    [[nodiscard]] QList<OsEntry> entries() const
    {
        return {};
    }
    [[nodiscard]] QString detect(const QString &) const
    {
        return {};
    }
};

#endif

/// Guards the database: libosinfo is not made for use from several threads.
QMutex &databaseMutex()
{
    static QMutex mutex;
    return mutex;
}

/// Call with the mutex held.
const Database &database()
{
    static const Database instance;
    return instance;
}

} // namespace

QList<OsEntry> builtIn()
{
    OsEntry linuxEntry;
    linuxEntry.id = u"linux"_s;
    linuxEntry.name = i18n("Other Linux");
    linuxEntry.family = OsFamily::Linux;
    linuxEntry.memoryMiB = 2048;
    linuxEntry.cpus = 2;
    linuxEntry.diskBytes = 20 * GiB;
    linuxEntry.virtioVideo = true;
    linuxEntry.virtioDisk = true;

    OsEntry bsdEntry;
    bsdEntry.id = u"bsd"_s;
    bsdEntry.name = i18n("Other BSD");
    bsdEntry.family = OsFamily::Bsd;
    bsdEntry.memoryMiB = 2048;
    bsdEntry.cpus = 2;
    bsdEntry.diskBytes = 20 * GiB;
    bsdEntry.virtioDisk = true;

    OsEntry windowsEntry;
    windowsEntry.id = u"windows"_s;
    windowsEntry.name = i18n("Other Microsoft Windows");
    windowsEntry.family = OsFamily::Windows;
    windowsEntry.memoryMiB = 4096;
    windowsEntry.cpus = 2;
    windowsEntry.diskBytes = 64 * GiB;

    OsEntry otherEntry;
    otherEntry.id = u"other"_s;
    otherEntry.name = i18n("Other system");
    otherEntry.memoryMiB = 1024;
    otherEntry.cpus = 1;
    otherEntry.diskBytes = 10 * GiB;
    otherEntry.virtioDisk = true;

    return {linuxEntry, bsdEntry, windowsEntry, otherEntry};
}

namespace
{

QList<OsEntry> applianceEntries()
{
    QList<OsEntry> entries;
    std::ranges::transform(Appliances::all(), std::back_inserter(entries), &Appliance::os);
    return entries;
}

} // namespace

bool hasDatabase()
{
    const QMutexLocker locker(&databaseMutex());
    return !database().entries().isEmpty();
}

QList<OsEntry> all()
{
    const QMutexLocker locker(&databaseMutex());
    static const QList<OsEntry> sorted = [] {
        QList<OsEntry> entries;
        const QList<OsGroup> groups = OsGroups::group(database().entries() + builtIn() + applianceEntries());
        for (const OsGroup &group : groups) {
            for (const OsProduct &product : group.products) {
                for (const OsRelease &release : product.releases) {
                    entries.append(release.entry);
                }
            }
        }
        return entries;
    }();
    return sorted;
}

std::optional<OsEntry> find(const QString &id)
{
    const QList<OsEntry> entries = all();
    const auto found = std::ranges::find(entries, id, &OsEntry::id);
    return found == entries.cend() ? std::nullopt : std::optional(*found);
}

namespace
{

/// The primary volume descriptor of an ISO file, or nothing.
QByteArray readVolumeDescriptor(const QString &isoPath)
{
    QFile file(isoPath);
    return file.open(QIODevice::ReadOnly) && file.seek(16LL * VolumeDescriptorBytes) ? file.read(VolumeDescriptorBytes) : QByteArray();
}

/// The label of an ISO file made by Microsoft, or nothing.
QString microsoftLabel(const QByteArray &volumeDescriptor)
{
    if (volumeDescriptor.size() < VolumeDescriptorBytes || !volumeDescriptor.startsWith("\1CD001")
        || volumeDescriptor.mid(318, 128).trimmed() != "MICROSOFT CORPORATION") {
        return {};
    }
    return QString::fromLatin1(volumeDescriptor.mid(40, 32)).trimmed();
}

} // namespace

bool is32BitWindows(const QByteArray &volumeDescriptor)
{
    return microsoftLabel(volumeDescriptor).contains(u"_X86FRE"_s);
}

bool is32BitWindows(const QString &isoPath)
{
    return is32BitWindows(readVolumeDescriptor(isoPath));
}

QString correctWindows(const QString &id, const QByteArray &volumeDescriptor)
{
    if (!id.isEmpty() && id != u"win11"_s) {
        return id;
    }
    static const QRegularExpression label(u"^(J_)?C[A-Z]{2,7}_X(64|86)FREE?_[A-Z]{2}-[A-Z]{2}_DV[59]\\z"_s);
    const QRegularExpressionMatch match = label.match(microsoftLabel(volumeDescriptor));
    if (!match.hasMatch()) {
        return id;
    }
    // Year and month of the creation. Windows 10 is from July 2015, Windows 11 from October
    // 2021, with images of it from a few months before.
    bool ok = false;
    const int month = volumeDescriptor.mid(813, 6).toInt(&ok);
    if (!ok || month < 201507) {
        return id;
    }
    // There is no 32-bit Windows 11.
    return month < 202106 || match.captured(2) == u"86"_s ? u"win10"_s : u"win11"_s;
}

std::optional<OsEntry> detect(const QString &isoPath)
{
    QString id;
    {
        const QMutexLocker locker(&databaseMutex());
        id = database().detect(isoPath);
    }
    id = correctWindows(id, readVolumeDescriptor(isoPath));
    return id.isEmpty() ? std::nullopt : find(id);
}

} // namespace PlasmaVm::OsList
