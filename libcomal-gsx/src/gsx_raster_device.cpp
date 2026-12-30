#include "comal_gsx_raster.h"

#include <QFontDatabase>
#include <algorithm>
#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QString>

namespace comal::gsx {

namespace {

QRgb toQRgb(Rgb c) { return qRgb(c.r, c.g, c.b); }

QPainterPath pathThrough(const std::vector<Point>& points)
{
    QPainterPath path(QPointF(points.front().x, points.front().y));
    for (std::size_t i = 1; i < points.size(); ++i) {
        path.lineTo(points[i].x, points[i].y);
    }
    return path;
}

/// A mask painter: no antialiasing, white on black, clipped to @p box.
void prepare(QPainter& painter, const QRect& box)
{
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setRenderHint(QPainter::TextAntialiasing, false);
    painter.setClipRect(box);
}

/// Qt's dash pattern (dash, gap, dash, ...) in units of the pen width, for a
/// 16-bit GSX line pattern. @p offset starts it at bit 15.
QList<qreal> dashesFor(std::uint16_t pattern, int width, qreal& offset)
{
    // Start Qt's pattern at a 1 bit that follows a 0 bit.
    auto bit = [&](int k) { return ((pattern >> (15 - (k % 16))) & 1) != 0; };
    int shift = 0;
    while (shift < 16 && !(bit(shift) && !bit(shift + 15))) {
        ++shift;
    }
    shift %= 16;
    QList<qreal> runs;
    bool on = true;
    int run = 0;
    for (int i = 0; i < 16; ++i) {
        if (bit(shift + i) != on) {
            runs.append(run / qreal(width));
            run = 0;
            on = !on;
        }
        ++run;
    }
    runs.append(run / qreal(width));
    if (runs.size() % 2) {
        runs.append(0);
    }
    offset = ((16 - shift) % 16) / qreal(width);
    return runs;
}

} // namespace

RasterGsxDevice::RasterGsxDevice(int width, int height)
    : width_(width)
    , height_(height)
    , image_(width, height, QImage::Format_RGB32)
    , area_(width, height, QImage::Format_ARGB32_Premultiplied)
    , on_(width, height, QImage::Format_ARGB32_Premultiplied)
{
    image_.fill(Qt::black);
    area_.fill(0);
    on_.fill(0);
}

QImage RasterGsxDevice::frame() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    QImage frame = image_.copy();
    if (cursor_) {
        // A crosshair of inverted pixels, so it shows on any colour.
        constexpr int kArm = 10;
        auto invert = [&](int x, int y) {
            if (x >= 0 && y >= 0 && x < width_ && y < height_) {
                frame.setPixel(x, y, frame.pixel(x, y) ^ 0x00FFFFFFu);
            }
        };
        for (int d = -kArm; d <= kArm; ++d) {
            invert(cursor_->x + d, cursor_->y);
            if (d != 0) {
                invert(cursor_->x, cursor_->y + d);
            }
        }
    }
    return frame;
}

void RasterGsxDevice::setCursor(std::optional<Point> position)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (cursor_ == position) {
            return;
        }
        cursor_ = position;
    }
    changed_ = true;
}

void RasterGsxDevice::clear(Rgb background)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        image_.fill(toQRgb(background));
    }
    changed_ = true;
}

void RasterGsxDevice::compose(const QRect& box, const QImage* on, const std::array<std::uint16_t, 16>* rows,
                              Rgb colour, WriteMode mode, Rgb background)
{
    const QRgb fg = toQRgb(colour);
    const QRgb bg = toQRgb(background);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (int y = box.top(); y <= box.bottom(); ++y) {
            const auto* area = reinterpret_cast<const QRgb*>(area_.constScanLine(y));
            const auto* bits = on ? reinterpret_cast<const QRgb*>(on->constScanLine(y)) : nullptr;
            auto* pixel = reinterpret_cast<QRgb*>(image_.scanLine(y));
            const std::uint16_t row = rows ? (*rows)[y & 15] : 0;
            for (int x = box.left(); x <= box.right(); ++x) {
                if (!area[x]) {
                    continue;
                }
                const bool set = bits ? bits[x] != 0 : (row & (0x8000 >> (x & 15))) != 0;
                switch (mode) {
                case WriteMode::Replace: pixel[x] = set ? fg : bg; break;
                case WriteMode::Transparent: if (set) pixel[x] = fg; break;
                case WriteMode::Xor: if (set) pixel[x] = 0xFF000000u | ((pixel[x] ^ fg) & 0x00FFFFFFu); break;
                case WriteMode::Erase: if (!set) pixel[x] = bg; break;
                }
            }
        }
    }
    QPainter clearArea(&area_);
    clearArea.setCompositionMode(QPainter::CompositionMode_Clear);
    clearArea.fillRect(box, Qt::transparent);
    if (on) {
        QPainter clearOn(&on_);
        clearOn.setCompositionMode(QPainter::CompositionMode_Clear);
        clearOn.fillRect(box, Qt::transparent);
    }
    changed_ = true;
}

void RasterGsxDevice::polyline(const std::vector<Point>& points, const LineStyle& style, WriteMode mode,
                               Rgb background)
{
    if (points.empty()) {
        return;
    }
    const int width = std::max(1, style.width);
    const QPainterPath path = pathThrough(points);
    const QRect box = path.boundingRect().toAlignedRect().adjusted(-width - 1, -width - 1, width + 1, width + 1)
                          .intersected(image_.rect());
    if (box.isEmpty()) {
        return;
    }
    const bool dot = std::all_of(points.begin(), points.end(), [&](const Point& p) { return p == points.front(); });
    auto draw = [&](QImage& mask, const QPen& pen) {
        QPainter painter(&mask);
        prepare(painter, box);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        if (dot) {
            painter.drawPoint(points.front().x, points.front().y);
        } else {
            painter.drawPath(path);
        }
    };
    QPen pen(Qt::white, width == 1 ? 0 : width, Qt::SolidLine, width == 1 ? Qt::SquareCap : Qt::FlatCap, Qt::MiterJoin);
    draw(area_, pen);
    const std::uint16_t pattern = linePattern(style.type);
    if (pattern == 0xFFFF || dot) {
        compose(box, &area_, nullptr, style.colour, mode, background);
        return;
    }
    qreal offset = 0;
    pen.setDashPattern(dashesFor(pattern, width, offset));
    pen.setDashOffset(offset);
    draw(on_, pen);
    compose(box, &on_, nullptr, style.colour, mode, background);
}

void RasterGsxDevice::fillPolygon(const std::vector<Point>& points, const FillStyle& style, WriteMode mode,
                                  Rgb background)
{
    if (points.size() < 3) {
        return;
    }
    QPolygon polygon;
    for (const Point& p : points) {
        polygon << QPoint(p.x, p.y);
    }
    const QRect box = polygon.boundingRect().intersected(image_.rect());
    if (box.isEmpty()) {
        return;
    }
    {
        QPainter painter(&area_);
        prepare(painter, box);
        painter.setPen(Qt::NoPen);
        painter.setBrush(Qt::white);
        // Odd-even, so a five-pointed star keeps its centre empty.
        painter.drawPolygon(polygon, Qt::OddEvenFill);
    }
    const std::array<std::uint16_t, 16> rows = fillPattern(style.interior, style.index);
    compose(box, nullptr, &rows, style.colour, mode, background);
}

std::optional<Rgb> RasterGsxDevice::pixel(Point position) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!image_.rect().contains(position.x, position.y)) {
        return std::nullopt;
    }
    const QRgb rgb = image_.pixel(position.x, position.y);
    return Rgb{static_cast<std::uint8_t>(qRed(rgb)), static_cast<std::uint8_t>(qGreen(rgb)),
               static_cast<std::uint8_t>(qBlue(rgb))};
}

QFont RasterGsxDevice::font(int cellHeight) const
{
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setPixelSize(std::max(1, cellHeight));
    font.setStyleStrategy(QFont::NoAntialias);
    return font;
}

TextSize RasterGsxDevice::textSize(int cellHeight) const
{
    const QFontMetrics metrics(font(cellHeight));
    const int width = metrics.horizontalAdvance(QLatin1Char('M'));
    return TextSize{width, metrics.capHeight(), width, metrics.height()};
}

void RasterGsxDevice::text(Point position, const std::string& text, const TextStyle& style, WriteMode mode,
                           Rgb background)
{
    const QString string = QString::fromLatin1(text.data(), static_cast<qsizetype>(text.size()));
    const QFont f = font(style.height);
    const QFontMetrics metrics(f);
    QTransform transform;
    transform.translate(position.x, position.y);
    transform.rotate(-style.angle / 10.0);
    // The character cells, from the top of the font to the bottom of descenders.
    const QRect cells(0, -metrics.ascent(), metrics.horizontalAdvance(string), metrics.height());
    const QRect box = transform.mapRect(cells).adjusted(-2, -2, 2, 2).intersected(image_.rect());
    if (box.isEmpty()) {
        return;
    }
    {
        QPainter painter(&area_);
        prepare(painter, box);
        painter.setTransform(transform);
        painter.fillRect(cells, Qt::white);
    }
    {
        QPainter painter(&on_);
        prepare(painter, box);
        painter.setTransform(transform);
        painter.setFont(f);
        painter.setPen(Qt::white);
        painter.drawText(0, 0, string);
    }
    compose(box, &on_, nullptr, style.colour, mode, background);
}

} // namespace comal::gsx
