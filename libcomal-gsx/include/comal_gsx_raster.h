#pragma once

// A GSX screen drawn into a QImage, for the IDE's Graphics panel and for
// tests that look at pixels. Separate from comal_gsx.h so that the engine
// does not need Qt's GUI module.

#include "comal_gsx.h"

#include <QFont>
#include <QImage>
#include <atomic>
#include <mutex>

class QRect;

namespace comal::gsx {

/// Draws on the thread that runs the Z80; frame() can be called from any
/// thread. Text needs a QGuiApplication.
class RasterGsxDevice final : public IGsxDevice {
public:
    explicit RasterGsxDevice(int width = 640, int height = 400);

    int width() const override { return width_; }
    int height() const override { return height_; }
    void clear(Rgb background) override;
    void polyline(const std::vector<Point>& points, const LineStyle& style, WriteMode mode, Rgb background) override;
    void fillPolygon(const std::vector<Point>& points, const FillStyle& style, WriteMode mode, Rgb background) override;
    void text(Point position, const std::string& text, const TextStyle& style, WriteMode mode, Rgb background) override;
    TextSize textSize(int cellHeight) const override;
    void setCursor(std::optional<Point> position) override;
    std::optional<Rgb> pixel(Point position) const override;

    /// A copy of the screen, with the graphics cursor drawn over it.
    QImage frame() const;
    /// True once after each change: the frame is worth showing again.
    bool takeChanged() { return changed_.exchange(false); }

private:
    QFont font(int cellHeight) const;
    /// Puts a primitive drawn into the masks on the screen, in @p box:
    /// area_ marks its pixels, @p on those of its pattern's 1 bits (or the
    /// fill pattern @p rows does). Then clears the masks again.
    void compose(const QRect& box, const QImage* on, const std::array<std::uint16_t, 16>* rows, Rgb colour,
                 WriteMode mode, Rgb background);

    int width_;
    int height_;
    mutable std::mutex mutex_;   // image_, which frame() reads from another thread
    QImage image_;
    QImage area_;                // masks, used only while drawing one primitive
    QImage on_;
    std::optional<Point> cursor_;   // guarded by mutex_
    std::atomic<bool> changed_{false};
};

} // namespace comal::gsx
