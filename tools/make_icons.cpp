// Generate platform app icons from resources/icon.png.
//
// The source artwork is a rounded card drawn on an opaque black square, so this
// tool cuts the card out and gives every platform transparent corners:
//   - macOS: Apple's grid (824 px squircle centred on a 1024 px canvas, drop shadow),
//            written as resources/platform/MAGE.icns
//   - Windows: rounded square with a small margin, written as resources/platform/mage.ico
//   - Linux: the same shape, written as resources/platform/hicolor/mage-<size>.png
// resources/platform/mage-256.png (the window icon and About picture) uses the
// Windows/Linux shape.
//
// Build and run:  cmake --build build --target make_icons && build/make_icons
// It finds the repository from its own source path, so it can run from anywhere.

#include <QBuffer>
#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QtEndian>
#include <QFileInfo>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <utility>
#include <vector>

namespace {

const QDir root = QFileInfo(QStringLiteral(__FILE__)).absoluteDir().filePath(QStringLiteral(".."));

bool fail(const QString &message)
{
    std::fprintf(stderr, "make_icons: %s\n", qPrintable(message));
    return false;
}

// The card is dark navy on pure black: find its edges along the centre lines,
// then step inwards past the anti-aliased rim.
QImage cutCard(const QImage &src)
{
    const auto isCard = [&](int x, int y) { return qBlue(src.pixel(x, y)) > 40; };
    const int cx = src.width() / 2, cy = src.height() / 2;
    int left = 0, right = src.width() - 1, top = 0, bottom = src.height() - 1;
    while (left < cx && !isCard(left, cy)) ++left;
    while (right > cx && !isCard(right, cy)) --right;
    while (top < cy && !isCard(cx, top)) ++top;
    while (bottom > cy && !isCard(cx, bottom)) --bottom;
    const int side = std::min(right - left, bottom - top);
    const int inset = side / 100;
    return src.copy(left + inset, top + inset, side - 2 * inset, side - 2 * inset);
}

// Superellipse approximation of Apple's continuous-corner squircle.
QPainterPath squircle(const QRectF &r)
{
    constexpr double n = 5.0;
    constexpr int steps = 720;
    QPainterPath path;
    const QPointF c = r.center();
    const double a = r.width() / 2, b = r.height() / 2;
    for (int i = 0; i < steps; ++i) {
        const double t = 2 * 3.14159265358979323846 * i / steps;
        const double ct = std::cos(t), st = std::sin(t);
        const QPointF p(c.x() + a * std::copysign(std::pow(std::abs(ct), 2 / n), ct),
                        c.y() + b * std::copysign(std::pow(std::abs(st), 2 / n), st));
        i == 0 ? path.moveTo(p) : path.lineTo(p);
    }
    path.closeSubpath();
    return path;
}

QPainterPath roundedSquare(const QRectF &r)
{
    QPainterPath path;
    path.addRoundedRect(r, r.width() * 0.2, r.height() * 0.2);
    return path;
}

// Three box-blur passes on the alpha channel approximate a Gaussian.
void blurAlpha(QImage &img, int radius)
{
    const int w = img.width(), h = img.height();
    std::vector<int> a(size_t(w) * h), tmp(a.size());
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            a[size_t(y) * w + x] = qAlpha(img.pixel(x, y));
    const auto pass = [&](std::vector<int> &from, std::vector<int> &to, bool horizontal) {
        const int len = horizontal ? w : h, lines = horizontal ? h : w;
        for (int line = 0; line < lines; ++line) {
            const auto at = [&](int i) -> int & {
                i = std::clamp(i, 0, len - 1);
                return horizontal ? from[size_t(line) * w + i] : from[size_t(i) * w + line];
            };
            int sum = 0;
            for (int i = -radius; i <= radius; ++i) sum += at(i);
            for (int i = 0; i < len; ++i) {
                (horizontal ? to[size_t(line) * w + i] : to[size_t(i) * w + line]) = sum / (2 * radius + 1);
                sum += at(i + radius + 1) - at(i - radius);
            }
        }
    };
    for (int i = 0; i < 3; ++i) {
        pass(a, tmp, true);
        pass(tmp, a, false);
    }
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            img.setPixel(x, y, qRgba(0, 0, 0, a[size_t(y) * w + x]));
}

QImage drawMaster(const QImage &card, const QRectF &shape, const QPainterPath &clip, bool shadow)
{
    QImage out(1024, 1024, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    if (shadow) {
        // Apple's template: black at 50 %, 28 px blur, 12 px down.
        QImage s(1024, 1024, QImage::Format_ARGB32);
        s.fill(Qt::transparent);
        QPainter sp(&s);
        sp.setRenderHint(QPainter::Antialiasing);
        sp.fillPath(clip.translated(0, 12), QColor(0, 0, 0, 128));
        sp.end();
        blurAlpha(s, 9);
        p.drawImage(0, 0, s);
    }
    p.setClipPath(clip);
    p.drawImage(shape, card);
    return out;
}

QImage scaled(const QImage &master, int size)
{
    return master.scaled(size, size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
        .convertToFormat(QImage::Format_ARGB32);
}

QByteArray png(const QImage &img)
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    img.save(&buffer, "PNG");
    return bytes;
}

bool write(const QString &path, const QByteArray &bytes)
{
    QFile f(root.filePath(path));
    if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size())
        return fail(QStringLiteral("cannot write %1").arg(path));
    std::printf("wrote %s\n", qPrintable(path));
    return true;
}

bool savePng(const QString &path, const QImage &img) { return write(path, png(img)); }

// ICO with PNG-compressed entries (Windows Vista and later).
QByteArray ico(const QImage &master, const std::vector<int> &sizes)
{
    QByteArray header(6, '\0'), dir, data;
    qToLittleEndian<quint16>(1, header.data() + 2);
    qToLittleEndian<quint16>(quint16(sizes.size()), header.data() + 4);
    quint32 offset = quint32(6 + 16 * sizes.size());
    for (int size : sizes) {
        const QByteArray image = png(scaled(master, size));
        QByteArray entry(16, '\0');
        entry[0] = char(size >= 256 ? 0 : size);
        entry[1] = char(size >= 256 ? 0 : size);
        qToLittleEndian<quint16>(1, entry.data() + 4);   // planes
        qToLittleEndian<quint16>(32, entry.data() + 6);  // bits per pixel
        qToLittleEndian<quint32>(quint32(image.size()), entry.data() + 8);
        qToLittleEndian<quint32>(offset, entry.data() + 12);
        offset += quint32(image.size());
        dir += entry;
        data += image;
    }
    return header + dir + data;
}

// ICNS with PNG payloads, one chunk per OSType.
QByteArray icns(const QImage &master)
{
    const std::pair<const char *, int> chunks[] = {
        {"icp4", 16}, {"icp5", 32}, {"icp6", 64}, {"ic07", 128}, {"ic08", 256}, {"ic09", 512},
        {"ic10", 1024}, {"ic11", 32}, {"ic12", 64}, {"ic13", 256}, {"ic14", 512},
    };
    QByteArray body;
    for (const auto &[type, size] : chunks) {
        const QByteArray image = png(scaled(master, size));
        QByteArray head(8, '\0');
        std::memcpy(head.data(), type, 4);
        qToBigEndian<quint32>(quint32(image.size() + 8), head.data() + 4);
        body += head + image;
    }
    QByteArray head(8, '\0');
    std::memcpy(head.data(), "icns", 4);
    qToBigEndian<quint32>(quint32(body.size() + 8), head.data() + 4);
    return head + body;
}

} // namespace

int main()
{
    const QImage src(root.filePath(QStringLiteral("resources/icon.png")));
    if (src.isNull())
        return fail(QStringLiteral("cannot read resources/icon.png")), 1;
    const QImage card = cutCard(src.convertToFormat(QImage::Format_ARGB32));

    const QRectF macShape(100, 100, 824, 824);
    const QImage mac = drawMaster(card, macShape, squircle(macShape), true);

    const QRectF flatShape(32, 32, 960, 960);
    const QImage flat = drawMaster(card, flatShape, roundedSquare(flatShape), false);

    bool ok = write(QStringLiteral("resources/platform/MAGE.icns"), icns(mac))
        && write(QStringLiteral("resources/platform/mage.ico"), ico(flat, {16, 24, 32, 48, 64, 128, 256}))
        && savePng(QStringLiteral("resources/platform/mage-256.png"), scaled(flat, 256))
        && write(QStringLiteral("resources/platform/mage.rc"), "IDI_ICON1 ICON \"mage.ico\"\n");
    for (int size : {16, 24, 32, 48, 64, 128, 256, 512})
        ok = ok && savePng(QStringLiteral("resources/platform/hicolor/mage-%1.png").arg(size), scaled(flat, size));
    return ok ? 0 : 1;
}
