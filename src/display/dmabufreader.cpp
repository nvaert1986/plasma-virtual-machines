// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "display/dmabufreader.h"

#include "display/framestore.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#include <QLoggingCategory>

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

#include <linux/magic.h>
#include <sys/vfs.h>

using namespace Qt::StringLiterals;

namespace PlasmaVm
{

namespace
{

Q_LOGGING_CATEGORY(dmabufLog, "plasmavm.display.dmabuf", QtWarningMsg)

constexpr qsizetype MaxPlanes = 4;
/// The memory has no layout that could be named.
constexpr quint64 UnknownLayout = 0x00ffffffffffffffULL;

template<typename Function>
Function function(const char *name)
{
    return reinterpret_cast<Function>(eglGetProcAddress(name)); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): this is how EGL gives them
}

bool has(const char *extensions, QByteArrayView wanted)
{
    const QList<QByteArray> all = QByteArray(extensions).split(' ');
    return std::ranges::any_of(all, [wanted](const QByteArray &extension) {
        return extension == wanted;
    });
}

/// Whether it is the memory of a graphics card. An ordinary file could become shorter while it is read.
bool isOfCard(const QDBusUnixFileDescriptor &memory)
{
    struct statfs system{};
    return ::fstatfs(memory.fileDescriptor(), &system) == 0 && system.f_type == DMA_BUF_MAGIC;
}

/// OpenGL as this file uses it. The functions come from EGL, so that no library of OpenGL has to be linked.
struct Functions {
    PFNGLGENTEXTURESPROC genTextures = function<PFNGLGENTEXTURESPROC>("glGenTextures");
    PFNGLDELETETEXTURESPROC deleteTextures = function<PFNGLDELETETEXTURESPROC>("glDeleteTextures");
    PFNGLBINDTEXTUREPROC bindTexture = function<PFNGLBINDTEXTUREPROC>("glBindTexture");
    PFNGLTEXPARAMETERIPROC texParameteri = function<PFNGLTEXPARAMETERIPROC>("glTexParameteri");
    PFNGLGENFRAMEBUFFERSPROC genFramebuffers = function<PFNGLGENFRAMEBUFFERSPROC>("glGenFramebuffers");
    PFNGLDELETEFRAMEBUFFERSPROC deleteFramebuffers = function<PFNGLDELETEFRAMEBUFFERSPROC>("glDeleteFramebuffers");
    PFNGLBINDFRAMEBUFFERPROC bindFramebuffer = function<PFNGLBINDFRAMEBUFFERPROC>("glBindFramebuffer");
    PFNGLFRAMEBUFFERTEXTURE2DPROC framebufferTexture = function<PFNGLFRAMEBUFFERTEXTURE2DPROC>("glFramebufferTexture2D");
    PFNGLCHECKFRAMEBUFFERSTATUSPROC checkFramebuffer = function<PFNGLCHECKFRAMEBUFFERSTATUSPROC>("glCheckFramebufferStatus");
    PFNGLREADPIXELSPROC readPixels = function<PFNGLREADPIXELSPROC>("glReadPixels");
    PFNGLPIXELSTOREIPROC pixelStore = function<PFNGLPIXELSTOREIPROC>("glPixelStorei");
    PFNGLGETERRORPROC getError = function<PFNGLGETERRORPROC>("glGetError");
    PFNGLGETSTRINGPROC getString = function<PFNGLGETSTRINGPROC>("glGetString");
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC imageToTexture = function<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>("glEGLImageTargetTexture2DOES");
    PFNEGLCREATEIMAGEKHRPROC createImage = function<PFNEGLCREATEIMAGEKHRPROC>("eglCreateImageKHR");
    PFNEGLDESTROYIMAGEKHRPROC destroyImage = function<PFNEGLDESTROYIMAGEKHRPROC>("eglDestroyImageKHR");

    [[nodiscard]] bool complete() const
    {
        return genTextures != nullptr && deleteTextures != nullptr && bindTexture != nullptr && texParameteri != nullptr && genFramebuffers != nullptr
            && deleteFramebuffers != nullptr && bindFramebuffer != nullptr && framebufferTexture != nullptr && checkFramebuffer != nullptr
            && readPixels != nullptr && pixelStore != nullptr && getError != nullptr && getString != nullptr && imageToTexture != nullptr
            && createImage != nullptr && destroyImage != nullptr;
    }
};

} // namespace

bool DmabufPicture::isSane() const
{
    constexpr uint Largest = FrameStore::MaxDimension;
    if (planes.isEmpty() || planes.size() > MaxPlanes || backingWidth == 0 || backingHeight == 0 || backingWidth > Largest || backingHeight > Largest) {
        return false;
    }
    const QRect whole(0, 0, static_cast<int>(backingWidth), static_cast<int>(backingHeight));
    if (screen.isEmpty() || !whole.contains(screen) || static_cast<qint64>(backingWidth) * backingHeight * 4 > FrameStore::MaxBytes) {
        return false;
    }
    return std::ranges::all_of(planes, [](const Plane &plane) {
        return plane.memory.isValid() && plane.stride > 0 && std::cmp_less_equal(plane.stride, FrameStore::MaxBytes)
            && std::cmp_less_equal(plane.offset, FrameStore::MaxBytes);
    });
}

/// One graphics card, with a context of OpenGL that no window has.
class DmabufReader::Card
{
public:
    explicit Card(EGLDisplay display)
        : m_display(display)
    {
        EGLint major = 0;
        EGLint minor = 0;
        if (eglInitialize(m_display, &major, &minor) != EGL_TRUE) {
            return;
        }
        const char *const extensions = eglQueryString(m_display, EGL_EXTENSIONS);
        if (!has(extensions, "EGL_EXT_image_dma_buf_import") || !has(extensions, "EGL_KHR_surfaceless_context") || eglBindAPI(EGL_OPENGL_ES_API) != EGL_TRUE) {
            return;
        }
        m_modifiers = has(extensions, "EGL_EXT_image_dma_buf_import_modifiers");
        constexpr std::array<EGLint, 5> Wanted{EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE};
        constexpr std::array<EGLint, 3> Version{EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
        EGLConfig config = nullptr;
        EGLint count = 0;
        if (eglChooseConfig(m_display, Wanted.data(), &config, 1, &count) != EGL_TRUE || count < 1) {
            config = EGL_NO_CONFIG_KHR;
        }
        m_context = eglCreateContext(m_display, config, EGL_NO_CONTEXT, Version.data());
        const Current current(*this);
        if (!current.is() || !m_gl.complete()) {
            return;
        }
        const auto *const own = reinterpret_cast<const char *>(m_gl.getString(GL_EXTENSIONS)); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
        m_bgra = has(own, "GL_EXT_read_format_bgra");
        m_gl.genFramebuffers(1, &m_framebuffer);
        m_gl.genTextures(1, &m_texture);
        m_works = has(own, "GL_OES_EGL_image");
    }
    ~Card()
    {
        if (m_context != EGL_NO_CONTEXT) {
            drop();
            if (const Current current(*this); current.is() && m_framebuffer != 0) {
                m_gl.deleteFramebuffers(1, &m_framebuffer);
                m_gl.deleteTextures(1, &m_texture);
            }
            eglDestroyContext(m_display, m_context);
        }
        // The display stays: Qt or another reader can have the same one.
    }
    Card(const Card &) = delete;
    Card &operator=(const Card &) = delete;
    Card(Card &&) = delete;
    Card &operator=(Card &&) = delete;

    [[nodiscard]] bool works() const
    {
        return m_works;
    }

    [[nodiscard]] bool take(const DmabufPicture &picture)
    {
        constexpr std::array<std::array<EGLint, 5>, MaxPlanes> Names{{
            {EGL_DMA_BUF_PLANE0_FD_EXT,
             EGL_DMA_BUF_PLANE0_OFFSET_EXT,
             EGL_DMA_BUF_PLANE0_PITCH_EXT,
             EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT,
             EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT},
            {EGL_DMA_BUF_PLANE1_FD_EXT,
             EGL_DMA_BUF_PLANE1_OFFSET_EXT,
             EGL_DMA_BUF_PLANE1_PITCH_EXT,
             EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT,
             EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT},
            {EGL_DMA_BUF_PLANE2_FD_EXT,
             EGL_DMA_BUF_PLANE2_OFFSET_EXT,
             EGL_DMA_BUF_PLANE2_PITCH_EXT,
             EGL_DMA_BUF_PLANE2_MODIFIER_LO_EXT,
             EGL_DMA_BUF_PLANE2_MODIFIER_HI_EXT},
            {EGL_DMA_BUF_PLANE3_FD_EXT,
             EGL_DMA_BUF_PLANE3_OFFSET_EXT,
             EGL_DMA_BUF_PLANE3_PITCH_EXT,
             EGL_DMA_BUF_PLANE3_MODIFIER_LO_EXT,
             EGL_DMA_BUF_PLANE3_MODIFIER_HI_EXT},
        }};
        QList<EGLint> attributes{EGL_WIDTH,
                                 static_cast<EGLint>(picture.backingWidth),
                                 EGL_HEIGHT,
                                 static_cast<EGLint>(picture.backingHeight),
                                 EGL_LINUX_DRM_FOURCC_EXT,
                                 static_cast<EGLint>(picture.fourcc)};
        for (qsizetype i = 0; i < picture.planes.size(); ++i) {
            const std::array<EGLint, 5> &name = Names.at(static_cast<std::size_t>(i));
            const DmabufPicture::Plane &plane = picture.planes.at(i);
            attributes << name[0] << plane.memory.fileDescriptor() << name[1] << static_cast<EGLint>(plane.offset) << name[2]
                       << static_cast<EGLint>(plane.stride);
            if (m_modifiers && picture.modifier != UnknownLayout) {
                attributes << name[3] << static_cast<EGLint>(picture.modifier & 0xffffffffU) << name[4] << static_cast<EGLint>(picture.modifier >> 32U);
            }
        }
        attributes << EGL_NONE;

        const Current current(*this);
        if (!current.is()) {
            return false;
        }
        drop();
        m_image = m_gl.createImage(m_display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr, attributes.constData());
        if (m_image == EGL_NO_IMAGE_KHR) {
            return false;
        }
        m_gl.bindTexture(GL_TEXTURE_2D, m_texture);
        m_gl.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        m_gl.texParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        m_gl.imageToTexture(GL_TEXTURE_2D, m_image);
        m_gl.bindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
        m_gl.framebufferTexture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_texture, 0);
        const bool complete = m_gl.checkFramebuffer(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        const bool clean = m_gl.getError() == GL_NO_ERROR;
        if (!complete || !clean) {
            drop();
        }
        return complete && clean;
    }

    /// The rows come in the order of the memory.
    [[nodiscard]] bool read(const QRect &area, QImage *part)
    {
        const Current current(*this);
        if (!current.is() || m_image == EGL_NO_IMAGE_KHR) {
            return false;
        }
        m_gl.bindFramebuffer(GL_FRAMEBUFFER, m_framebuffer);
        m_gl.pixelStore(GL_PACK_ALIGNMENT, 4);
        m_gl.readPixels(area.x(), area.y(), area.width(), area.height(), m_bgra ? GL_BGRA_EXT : GL_RGBA, GL_UNSIGNED_BYTE, part->bits());
        if (m_gl.getError() != GL_NO_ERROR) {
            return false;
        }
        if (!m_bgra) {
            *part = std::move(*part).rgbSwapped();
        }
        return true;
    }

    void drop()
    {
        if (m_image != EGL_NO_IMAGE_KHR) {
            m_gl.destroyImage(m_display, m_image);
            m_image = EGL_NO_IMAGE_KHR;
        }
    }

private:
    /// Uses the context of the card for a moment and puts back the one that was there, which can be Qt's.
    class Current
    {
    public:
        explicit Current(const Card &card)
            : m_card(card)
            , m_api(eglQueryAPI())
            , m_display(eglGetCurrentDisplay())
            , m_context(eglGetCurrentContext())
            , m_draw(eglGetCurrentSurface(EGL_DRAW))
            , m_read(eglGetCurrentSurface(EGL_READ))
        {
            m_is = card.m_context != EGL_NO_CONTEXT && eglBindAPI(EGL_OPENGL_ES_API) == EGL_TRUE
                && eglMakeCurrent(card.m_display, EGL_NO_SURFACE, EGL_NO_SURFACE, card.m_context) == EGL_TRUE;
        }
        ~Current()
        {
            if (m_context != EGL_NO_CONTEXT) {
                eglMakeCurrent(m_display, m_draw, m_read, m_context);
            } else if (m_is) {
                eglMakeCurrent(m_card.m_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            }
            eglBindAPI(m_api);
        }
        Current(const Current &) = delete;
        Current &operator=(const Current &) = delete;
        Current(Current &&) = delete;
        Current &operator=(Current &&) = delete;

        [[nodiscard]] bool is() const
        {
            return m_is;
        }

    private:
        const Card &m_card;
        EGLenum m_api;
        EGLDisplay m_display;
        EGLContext m_context;
        EGLSurface m_draw;
        EGLSurface m_read;
        bool m_is = false;
    };

    EGLDisplay m_display;
    EGLContext m_context = EGL_NO_CONTEXT;
    EGLImageKHR m_image = EGL_NO_IMAGE_KHR;
    Functions m_gl;
    GLuint m_framebuffer = 0;
    GLuint m_texture = 0;
    bool m_modifiers = false;
    bool m_bgra = false;
    bool m_works = false;
};

DmabufReader::DmabufReader(QString node)
    : m_node(std::move(node))
{
}

DmabufReader::~DmabufReader() = default;

bool DmabufReader::take(const DmabufPicture &picture)
{
    clear();
    if (!picture.isSane() || !std::ranges::all_of(picture.planes, isOfCard, &DmabufPicture::Plane::memory)) {
        return false;
    }
    if (!m_looked) {
        m_looked = true;
        const char *const client = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
        const auto queryDevices = function<PFNEGLQUERYDEVICESEXTPROC>("eglQueryDevicesEXT");
        const auto deviceText = function<PFNEGLQUERYDEVICESTRINGEXTPROC>("eglQueryDeviceStringEXT");
        const auto platformDisplay = function<PFNEGLGETPLATFORMDISPLAYEXTPROC>("eglGetPlatformDisplayEXT");
        std::array<EGLDeviceEXT, 16> devices{};
        EGLint count = 0;
        if (!has(client, "EGL_EXT_platform_device") || queryDevices == nullptr || deviceText == nullptr || platformDisplay == nullptr
            || queryDevices(static_cast<EGLint>(devices.size()), devices.data(), &count) != EGL_TRUE) {
            qCWarning(dmabufLog, "EGL cannot tell which graphics cards there are");
            return false;
        }
        for (EGLint i = 0; i < count; ++i) {
            EGLDeviceEXT device = devices.at(static_cast<std::size_t>(i));
            const char *const abilities = deviceText(device, EGL_EXTENSIONS);
            // The one without a graphics card reads the memory itself, which only sometimes gives the picture.
            if (has(abilities, "EGL_MESA_device_software")) {
                continue;
            }
            if (const char *const node = has(abilities, "EGL_EXT_device_drm_render_node") ? deviceText(device, EGL_DRM_RENDER_NODE_FILE_EXT) : nullptr;
                node != nullptr && !m_node.isEmpty() && m_node != QString::fromLocal8Bit(node)) {
                continue;
            }
            EGLDisplay display = platformDisplay(EGL_PLATFORM_DEVICE_EXT, device, nullptr);
            if (display == EGL_NO_DISPLAY) {
                continue;
            }
            if (auto card = std::make_unique<Card>(display); card->works()) {
                m_cards.push_back(std::move(card));
            }
        }
    }
    for (std::unique_ptr<Card> &card : m_cards) {
        if (card->take(picture)) {
            m_card = card.get();
            m_screen = picture.screen;
            m_rows = static_cast<int>(picture.backingHeight);
            m_topFirst = picture.topFirst;
            qCDebug(dmabufLog) << m_node << "took" << picture.screen << "of" << picture.backingWidth << picture.backingHeight << "format" << Qt::hex
                               << picture.fourcc << picture.modifier << Qt::dec << "parts" << picture.planes.size() << "stride"
                               << picture.planes.constFirst().stride << "top first" << picture.topFirst;
            // The next pictures most likely come from the same card.
            std::swap(card, m_cards.front());
            return true;
        }
    }
    qCWarning(dmabufLog, "none of the %d graphics cards can use the picture of QEMU", static_cast<int>(m_cards.size()));
    return false;
}

bool DmabufReader::read(const QRect &area, QImage *image)
{
    if (m_card == nullptr || image->size() != m_screen.size() || image->format() != QImage::Format_RGB32 || area.isEmpty() || !image->rect().contains(area)) {
        return false;
    }
    // The place on the screen counts from the top, also when the memory begins with the lowest row.
    const int top = m_screen.y() + area.y();
    const int first = m_topFirst ? top : m_rows - top - area.height();
    QImage part(area.size(), QImage::Format_RGB32);
    if (part.isNull() || !m_card->read(QRect(m_screen.x() + area.x(), first, area.width(), area.height()), &part)) {
        return false;
    }
    for (int row = 0; row < area.height(); ++row) {
        const int target = area.y() + (m_topFirst ? row : area.height() - 1 - row);
        std::memcpy(image->scanLine(target) + (static_cast<qsizetype>(area.x()) * 4), part.constScanLine(row), static_cast<std::size_t>(area.width()) * 4);
    }
    return true;
}

void DmabufReader::clear()
{
    if (m_card != nullptr) {
        m_card->drop();
        m_card = nullptr;
    }
}

} // namespace PlasmaVm
