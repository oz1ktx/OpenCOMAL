#pragma once

// GSX-80 graphics for CP/M programs: BDOS function 115.
//
// GsxEngine decodes the program's parameter block and does what Digital
// Research's GDOS and a device driver did together: it keeps the drawing
// attributes, converts normalized coordinates (0..32767, origin bottom left)
// to device pixels, and turns markers, arcs and circles into lines and
// polygons. An IGsxDevice only draws lines, filled polygons and text.
//
// GsxExtension plugs the engine into the CP/M emulation (libcomal-cpm) as a
// BDOS extension. libcomal-cpm itself knows nothing about graphics.

#include "comal_cpm_backend.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace comal::gsx {

/// A device pixel; (0, 0) is the top left corner.
struct Point {
    int x{0};
    int y{0};
    bool operator==(const Point&) const = default;
};

struct Rgb {
    std::uint8_t r{0};
    std::uint8_t g{0};
    std::uint8_t b{0};
    bool operator==(const Rgb&) const = default;
};

/// GSX function 32.
enum class WriteMode {
    Replace = 1,       ///< pattern 1 bits in the colour, 0 bits in the background colour
    Transparent = 2,   ///< 1 bits in the colour, 0 bits left alone
    Xor = 3,           ///< 1 bits inverted with the colour
    Erase = 4,         ///< 0 bits in the background colour, 1 bits left alone
};

/// Line types (GSX function 15), as 16-bit patterns that repeat along the line.
constexpr int kLineTypes = 6;
std::uint16_t linePattern(int type);

struct LineStyle {
    Rgb colour;
    int type{1};    ///< 1 solid, 2 long dash, 3 dotted, 4 dash-dot, 5 dashed, 6 dash-dot-dot
    int width{1};   ///< pixels
};

/// Fill interiors (GSX function 23).
enum class Interior { Hollow = 0, Solid = 1, Pattern = 2, Hatch = 3 };
constexpr int kFillPatterns = 6;   ///< grey levels, GSX function 24
constexpr int kFillHatches = 6;

/// The 16x16 pattern of a fill style: bit 15 of row 0 is the top left pixel.
/// The pattern is anchored at device pixel (0, 0).
std::array<std::uint16_t, 16> fillPattern(Interior interior, int index);

struct FillStyle {
    Rgb colour;
    Interior interior{Interior::Solid};
    int index{1};
};

struct TextStyle {
    Rgb colour;
    int height{8};   ///< character cell height in pixels, as returned by IGsxDevice::textSize
    int angle{0};    ///< tenths of a degree, anticlockwise from left-to-right
};

/// Text sizes in pixels.
struct TextSize {
    int charWidth{0};
    int charHeight{0};   ///< baseline to the top of a capital
    int cellWidth{0};
    int cellHeight{0};
};

/// Where GSX output appears. Called on the thread that runs the Z80.
class IGsxDevice {
public:
    virtual ~IGsxDevice() = default;
    virtual int width() const = 0;    ///< pixels
    virtual int height() const = 0;
    /// Pixel size in micrometres; programs use the ratio to keep circles round.
    virtual int pixelWidthUm() const { return 300; }
    virtual int pixelHeightUm() const { return 300; }

    virtual void clear(Rgb background) = 0;
    virtual void polyline(const std::vector<Point>& points, const LineStyle& style, WriteMode mode,
                          Rgb background) = 0;
    /// Fills the polygon's interior. The engine draws the outline itself.
    virtual void fillPolygon(const std::vector<Point>& points, const FillStyle& style, WriteMode mode,
                             Rgb background) = 0;
    /// Text with the left end of its baseline at @p position. Characters are 8-bit.
    virtual void text(Point position, const std::string& text, const TextStyle& style, WriteMode mode,
                      Rgb background) = 0;
    /// The size the device uses when asked for characters @p cellHeight pixels high.
    virtual TextSize textSize(int cellHeight) const = 0;
    /// GSX function 4, and the end of a call that drew: output may be shown now.
    virtual void update() {}
    /// The graphics cursor (locator input, escapes 18 and 19), shown over the
    /// picture without changing it; nullopt hides it.
    virtual void setCursor(std::optional<Point> /*position*/) {}
    /// The colour on the screen at @p position, for Inquire Cell Array;
    /// nullopt when the device cannot read back.
    virtual std::optional<Rgb> pixel(Point /*position*/) const { return std::nullopt; }
};

/// A pointing device over the GSX screen, such as the mouse over the IDE's
/// Graphics panel. Called on the thread that runs the Z80; implementations
/// must be thread-safe.
class IGsxPointer {
public:
    virtual ~IGsxPointer() = default;
    /// Where the pointer is, in device pixels; nullopt when it is not over the screen.
    virtual std::optional<Point> pointerPosition() = 0;
    /// A button pressed since the last call (1 left, 2 right), and where.
    struct Press {
        int button{1};
        Point position;
    };
    virtual std::optional<Press> takePointerPress() = 0;
};

/// The GSX state of one program: open workstation, attributes and palette.
class GsxEngine {
public:
    /// @p pointer, if given, moves the locator and ends it with a click;
    /// without one, the locator is moved with cursor keys only.
    explicit GsxEngine(IGsxDevice& device, IGsxPointer* pointer = nullptr);

    /// One BDOS 115 call: @p parameterBlock is DE, the address of the five
    /// array addresses CONTRL, INTIN, PTSIN, INTOUT, PTSOUT. The text screen
    /// escapes write VT100 sequences to the console.
    void call(std::uint16_t parameterBlock, cpm::IBdosServices& services);

    /// The text screen the escapes address (function 5).
    static constexpr int kTextRows = 24;
    static constexpr int kTextColumns = 80;

    bool isOpen() const { return open_; }
    void setPointer(IGsxPointer* pointer) { pointer_ = pointer; }
    static constexpr int kColours = 16;

private:
    struct Call;
    void openWorkstation(Call& c);
    void escape(Call& c, cpm::IBdosServices& services);
    /// A key from the console terminal, with VT100 cursor and page keys (and
    /// WordStar's ^E ^X ^S ^D) decoded; raw holds the bytes it came as.
    struct Key {
        enum class Kind { Char, Up, Down, Left, Right, PageUp, PageDown };
        Kind kind{Kind::Char};
        std::uint8_t ch{0};
        std::string raw;
    };
    /// The next key, waiting for one when @p wait; nullopt when there is none
    /// (sample) or input has ended.
    static std::optional<Key> readKey(cpm::IBdosServices& services, bool wait);
    /// Gives a key back to the program, which reads it next.
    static void unreadKey(cpm::IBdosServices& services, const Key& key);

    void readLocator(Call& c, cpm::IBdosServices& services);
    /// One key while the locator is read: moves it (cursor keys) and returns
    /// nullopt, or returns the key that ends the input.
    std::optional<int> locatorKey(const Key& key);
    void readValuator(Call& c, cpm::IBdosServices& services);
    void readChoice(Call& c, cpm::IBdosServices& services);
    void readString(Call& c, cpm::IBdosServices& services);
    void drawCellArray(Call& c);
    void inquireCellArray(Call& c);
    void writeWorkstationInfo(Call& c);
    void drawPolyline(const std::vector<Point>& points, const LineStyle& style);
    void drawFilled(const std::vector<Point>& points);
    void drawMarkers(const std::vector<Point>& points);
    void drawText(Call& c, Point position, int firstChar, int count);
    void drawGdp(Call& c);
    std::vector<Point> arcPoints(Point centre, int radius, int startAngle, int endAngle) const;

    Point toDevice(int x, int y) const;
    int toDeviceX(int size) const;
    int toDeviceY(int size) const;
    int toNdcX(int pixels) const;
    int toNdcY(int pixels) const;
    Rgb colour(int index) const;
    void resetAttributes();

    IGsxDevice& device_;
    IGsxPointer* pointer_;
    bool open_{false};
    std::array<Rgb, kColours> palette_{};
    std::array<std::array<int, 3>, kColours> requested_{};   // RGB 0..1000 as the program set it
    int lineColour_{1};
    int lineType_{1};
    int lineWidth_{1};
    int markerColour_{1};
    int markerType_{3};
    int markerHeight_{8};
    int textColour_{1};
    int textHeight_{8};
    int textAngle_{0};
    int fillColour_{1};
    Interior fillInterior_{Interior::Hollow};
    int fillIndex_{1};
    WriteMode writeMode_{WriteMode::Replace};
    int cursorRow_{1};      // text screen, 1-based, as far as the escapes moved it
    int cursorColumn_{1};
    // Function 33: which input classes (1 locator, 2 valuator, 3 choice, 4 string) are in sample mode.
    std::array<bool, 5> sampleMode_{};
    Point locator_;               // where the locator is, in device pixels
    std::optional<int> pendingKey_;   // sample mode: a key or click held back while a move is reported
};

/// If the program at 0100h starts with the loader GENGRAF puts in front of
/// GSX programs (it loads GSX.SYS and a driver named in ASSIGN.SYS), moves
/// the program behind it down to 0100h, as the loader would after loading
/// GSX. Returns false, and changes nothing, for any other program.
bool skipGengrafLoader(cpm::IZ80Memory& memory);

/// GSX as a BDOS extension: function 115 goes to a GsxEngine drawing on
/// @p device, and GENGRAF's loader is skipped because GSX is already there.
class GsxExtension final : public cpm::IBdosExtension {
public:
    explicit GsxExtension(IGsxDevice& device, IGsxPointer* pointer = nullptr) : engine_(device, pointer) {}
    static constexpr std::uint8_t kBdosFunction = 115;

    bool handlesBdosFunction(std::uint8_t function) const override { return function == kBdosFunction; }
    std::uint16_t bdosCall(std::uint8_t function, std::uint16_t de, cpm::IBdosServices& services) override;
    void programStarting(cpm::IZ80Memory& memory) override;

    const GsxEngine& engine() const { return engine_; }
    /// The pointer for the locator; nullptr: cursor keys only.
    void setPointer(IGsxPointer* pointer) { engine_.setPointer(pointer); }

private:
    GsxEngine engine_;
};

/// A device that draws nothing and lists what it was asked to do (tests).
class RecordingGsxDevice final : public IGsxDevice {
public:
    RecordingGsxDevice(int width = 640, int height = 400) : width_(width), height_(height) {}
    int width() const override { return width_; }
    int height() const override { return height_; }
    void clear(Rgb background) override;
    void polyline(const std::vector<Point>& points, const LineStyle& style, WriteMode mode, Rgb background) override;
    void fillPolygon(const std::vector<Point>& points, const FillStyle& style, WriteMode mode, Rgb background) override;
    void text(Point position, const std::string& text, const TextStyle& style, WriteMode mode, Rgb background) override;
    TextSize textSize(int cellHeight) const override;

    /// One line per call, such as "polyline 2 (0,399) (639,0) colour=255,255,255 type=1 width=1 mode=1".
    std::vector<std::string> calls;

private:
    int width_;
    int height_;
};

} // namespace comal::gsx
