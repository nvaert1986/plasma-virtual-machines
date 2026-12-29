// SPDX-FileCopyrightText: 2026 The plasma-virtual-machines authors
// SPDX-License-Identifier: GPL-2.0-or-later

// Pictures from a graphics card (GL-4, GL-6). They are drawn on the graphics cards of this computer, without a window (TST-51).

#include "display/dmabufreader.h"
#include "display/framestore.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#include <QTemporaryFile>
#include <QTest>

#include <array>
#include <unistd.h>

using namespace PlasmaVm;
using namespace Qt::StringLiterals;

namespace
{

constexpr int Width = 320;
constexpr int Height = 200;

template<typename Function>
Function function(const char *name)
{
    return reinterpret_cast<Function>(eglGetProcAddress(name)); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): this is how EGL gives them
}

QList<EGLDeviceEXT> devices()
{
    const auto query = function<PFNEGLQUERYDEVICESEXTPROC>("eglQueryDevicesEXT");
    std::array<EGLDeviceEXT, 16> all{};
    EGLint count = 0;
    if (query == nullptr || query(static_cast<EGLint>(all.size()), all.data(), &count) != EGL_TRUE) {
        return {};
    }
    return QList<EGLDeviceEXT>(all.begin(), all.begin() + count);
}

/// Every pixel says where it is.
QRgb colourAt(int x, int y)
{
    return qRgb(x % 256, y, 77);
}

/// Something that draws, as QEMU does.
class Drawer
{
public:
    explicit Drawer(EGLDeviceEXT device)
        : m_display(function<PFNEGLGETPLATFORMDISPLAYEXTPROC>("eglGetPlatformDisplayEXT")(EGL_PLATFORM_DEVICE_EXT, device, nullptr))
    {
        constexpr std::array<EGLint, 3> Version{EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
        if (eglInitialize(m_display, nullptr, nullptr) != EGL_TRUE || !QByteArray(eglQueryString(m_display, EGL_EXTENSIONS)).contains("dma_buf_export")) {
            return;
        }
        eglBindAPI(EGL_OPENGL_ES_API);
        m_context = eglCreateContext(m_display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, Version.data());
    }
    ~Drawer()
    {
        eglMakeCurrent(m_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (m_context != EGL_NO_CONTEXT) {
            eglDestroyContext(m_display, m_context);
        }
    }
    Drawer(const Drawer &) = delete;
    Drawer &operator=(const Drawer &) = delete;
    Drawer(Drawer &&) = delete;
    Drawer &operator=(Drawer &&) = delete;

    /// Not valid when this card cannot give a picture away, as with software.
    [[nodiscard]] DmabufPicture draw() const
    {
        DmabufPicture picture;
        if (m_context == EGL_NO_CONTEXT || eglMakeCurrent(m_display, EGL_NO_SURFACE, EGL_NO_SURFACE, m_context) != EGL_TRUE) {
            return picture;
        }
        QByteArray pixels(Width * Height * 4, '\xff');
        for (int y = 0; y < Height; ++y) {
            for (int x = 0; x < Width; ++x) {
                const qsizetype at = ((static_cast<qsizetype>(y) * Width) + x) * 4;
                pixels[at] = static_cast<char>(qRed(colourAt(x, y)));
                pixels[at + 1] = static_cast<char>(qGreen(colourAt(x, y)));
                pixels[at + 2] = static_cast<char>(qBlue(colourAt(x, y)));
            }
        }
        GLuint texture = 0;
        function<PFNGLGENTEXTURESPROC>("glGenTextures")(1, &texture);
        function<PFNGLBINDTEXTUREPROC>("glBindTexture")(GL_TEXTURE_2D, texture);
        function<PFNGLTEXIMAGE2DPROC>("glTexImage2D")(GL_TEXTURE_2D, 0, GL_RGBA, Width, Height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        const EGLImageKHR image = function<PFNEGLCREATEIMAGEKHRPROC>("eglCreateImageKHR")(m_display,
                                                                                          m_context,
                                                                                          EGL_GL_TEXTURE_2D_KHR,
                                                                                          reinterpret_cast<EGLClientBuffer>(static_cast<quintptr>(texture)),
                                                                                          nullptr); // NOLINT
        int fourcc = 0;
        int planes = 0;
        EGLuint64KHR modifier = 0;
        std::array<int, 4> memory{-1, -1, -1, -1};
        std::array<EGLint, 4> strides{};
        std::array<EGLint, 4> offsets{};
        if (image == EGL_NO_IMAGE_KHR
            || function<PFNEGLEXPORTDMABUFIMAGEQUERYMESAPROC>("eglExportDMABUFImageQueryMESA")(m_display, image, &fourcc, &planes, &modifier) != EGL_TRUE
            || planes > 4
            || function<PFNEGLEXPORTDMABUFIMAGEMESAPROC>("eglExportDMABUFImageMESA")(m_display, image, memory.data(), strides.data(), offsets.data())
                != EGL_TRUE) {
            return picture;
        }
        // As QEMU does it: first the memory is given away, then the picture is drawn.
        function<PFNGLTEXSUBIMAGE2DPROC>("glTexSubImage2D")(GL_TEXTURE_2D, 0, 0, 0, Width, Height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.constData());
        function<PFNGLFINISHPROC>("glFinish")();
        for (int i = 0; i < planes; ++i) {
            const auto at = static_cast<std::size_t>(i);
            DmabufPicture::Plane plane;
            plane.memory.giveFileDescriptor(memory.at(at) >= 0 ? memory.at(at) : ::dup(memory.front()));
            plane.offset = static_cast<uint>(offsets.at(at));
            plane.stride = static_cast<uint>(strides.at(at));
            picture.planes.append(plane);
        }
        picture.backingWidth = Width;
        picture.backingHeight = Height;
        picture.screen = QRect(0, 0, Width, Height);
        picture.fourcc = static_cast<uint>(fourcc);
        picture.modifier = modifier;
        return picture;
    }

private:
    EGLDisplay m_display;
    EGLContext m_context = EGL_NO_CONTEXT;
};

int wrongPixels(const QImage &image, const QPoint &shift = {})
{
    int wrong = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            wrong += image.pixel(x, y) == colourAt(x + shift.x(), y + shift.y()) ? 0 : 1;
        }
    }
    return wrong;
}

DmabufPicture invented()
{
    QTemporaryFile file;
    DmabufPicture picture;
    if (file.open()) {
        file.resize(static_cast<qint64>(Width) * Height * 4);
        picture.planes = {{.memory = QDBusUnixFileDescriptor(file.handle()), .offset = 0, .stride = Width * 4}};
    }
    picture.backingWidth = Width;
    picture.backingHeight = Height;
    picture.screen = QRect(0, 0, Width, Height);
    picture.fourcc = 0x34325258;
    return picture;
}

} // namespace

class DmabufTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void drawn_data()
    {
        QTest::addColumn<int>("number");
        const qsizetype count = devices().size();
        QTest::newRow("0") << 0;
        for (int i = 1; i < count; ++i) {
            QTest::newRow(qPrintable(QString::number(i))) << i;
        }
    }

    void drawn()
    {
        QFETCH(const int, number);
        const QList<EGLDeviceEXT> all = devices();
        if (all.size() <= number) {
            QSKIP("no graphics card");
        }
        const Drawer drawer(all.at(number));
        DmabufPicture picture = drawer.draw();
        if (picture.planes.isEmpty()) {
            QSKIP("this one cannot give a picture away");
        }
        DmabufReader reader;
        QVERIFY(reader.take(picture));
        QImage image(Width, Height, QImage::Format_RGB32);
        image.fill(Qt::black);
        QVERIFY(reader.read(image.rect(), &image));
        QCOMPARE(wrongPixels(image), 0);
        // The context of whoever used EGL before is still there.
        QVERIFY(eglGetCurrentContext() != EGL_NO_CONTEXT);

        // Only a part.
        image.fill(Qt::black);
        QVERIFY(reader.read(QRect(10, 20, 30, 40), &image));
        QCOMPARE(image.pixel(9, 20), qRgb(0, 0, 0));
        QCOMPARE(image.pixel(10, 19), qRgb(0, 0, 0));
        QCOMPARE(image.pixel(10, 20), colourAt(10, 20));
        QCOMPARE(image.pixel(39, 59), colourAt(39, 59));
        QCOMPARE(image.pixel(40, 59), qRgb(0, 0, 0));

        // The first row is the lowest one.
        picture.topFirst = false;
        QVERIFY(reader.take(picture));
        QVERIFY(reader.read(image.rect(), &image));
        QCOMPARE(wrongPixels(image.flipped(Qt::Vertical)), 0);
        QVERIFY(reader.read(QRect(0, 0, 1, 1), &image));
        QCOMPARE(image.pixel(0, 0), colourAt(0, Height - 1));

        // The screen is a part of the picture.
        picture.topFirst = true;
        picture.screen = QRect(5, 7, 100, 50);
        QVERIFY(reader.take(picture));
        QVERIFY(!reader.read(image.rect(), &image));
        image = QImage(100, 50, QImage::Format_RGB32);
        QVERIFY(!reader.read(QRect(90, 0, 11, 1), &image));
        QVERIFY(reader.read(image.rect(), &image));
        QCOMPARE(wrongPixels(image, {5, 7}), 0);
        picture.topFirst = false;
        QVERIFY(reader.take(picture));
        QVERIFY(reader.read(image.rect(), &image));
        QCOMPARE(image.pixel(0, 0), colourAt(5, Height - 1 - 7));
        QCOMPARE(image.pixel(99, 49), colourAt(104, Height - 1 - 56));

        reader.clear();
        QVERIFY(!reader.read(image.rect(), &image));
    }

    // SCR-8: whoever sends the picture is not trusted.
    void refused()
    {
        QVERIFY(invented().isSane());
        const auto isSaneWith = [](const auto &change) {
            DmabufPicture picture = invented();
            change(picture);
            return picture.isSane();
        };
        QVERIFY(!isSaneWith([](DmabufPicture &p) {
            p.planes.clear();
        }));
        QVERIFY(!isSaneWith([](DmabufPicture &p) {
            p.planes = QList<DmabufPicture::Plane>(5, p.planes.constFirst());
        }));
        QVERIFY(!isSaneWith([](DmabufPicture &p) {
            p.planes.first().memory = {};
        }));
        QVERIFY(!isSaneWith([](DmabufPicture &p) {
            p.planes.first().stride = 0;
        }));
        QVERIFY(!isSaneWith([](DmabufPicture &p) {
            p.planes.first().offset = 0xffffffffU;
        }));
        QVERIFY(!isSaneWith([](DmabufPicture &p) {
            p.backingWidth = 0;
        }));
        QVERIFY(!isSaneWith([](DmabufPicture &p) {
            p.backingHeight = 0xffffffffU;
        }));
        QVERIFY(!isSaneWith([](DmabufPicture &p) {
            p.screen = {};
        }));
        QVERIFY(!isSaneWith([](DmabufPicture &p) {
            p.screen.translate(1, 0);
        }));
    }

    // A file that is no memory of a graphics card.
    void noPicture()
    {
        DmabufReader reader;
        QVERIFY(!reader.take(invented()));
        QImage image(Width, Height, QImage::Format_RGB32);
        QVERIFY(!reader.read(image.rect(), &image));
    }
};

QTEST_GUILESS_MAIN(DmabufTest)
#include "dmabuftest.moc"
