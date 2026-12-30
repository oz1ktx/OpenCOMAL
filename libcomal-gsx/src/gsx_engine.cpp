#include "comal_gsx.h"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <numbers>
#include <thread>
#include <utility>

namespace comal::gsx {

namespace {

// GSX function numbers (CONTRL[0]).
enum Function {
    kOpenWorkstation = 1,
    kCloseWorkstation = 2,
    kClearWorkstation = 3,
    kUpdateWorkstation = 4,
    kEscape = 5,
    kPolyline = 6,
    kPolymarker = 7,
    kText = 8,
    kFilledArea = 9,
    kCellArray = 10,
    kGdp = 11,
    kTextHeight = 12,
    kTextDirection = 13,
    kSetColour = 14,
    kLineType = 15,
    kLineWidth = 16,
    kLineColour = 17,
    kMarkerType = 18,
    kMarkerHeight = 19,
    kMarkerColour = 20,
    kTextFont = 21,
    kTextColour = 22,
    kFillInterior = 23,
    kFillIndex = 24,
    kFillColour = 25,
    kInquireColour = 26,
    kInquireCellArray = 27,
    kReadLocator = 28,
    kReadValuator = 29,
    kReadChoice = 30,
    kReadString = 31,
    kWriteMode = 32,
    kInputMode = 33,
};

// General drawing primitives (function 11, CONTRL[5]).
enum Gdp { kBar = 1, kArc = 2, kPie = 3, kCircle = 4, kGdpText = 5, kGdpCount = 5 };

constexpr int kMarkerTypes = 5;   // dot, plus, asterisk, circle, diagonal cross
constexpr int kMinCellHeight = 8;
constexpr int kMaxCellHeight = 128;
constexpr int kDefaultCellHeight = 16;
constexpr int kMaxLineWidth = 16;
constexpr int kMinMarkerHeight = 3;
constexpr int kMaxMarkerHeight = 128;
constexpr int kDefaultMarkerHeight = 9;
// Programs do not always set the counts in CONTRL; keep a bad one from
// reading the whole of memory.
constexpr int kMaxCount = 1024;
constexpr int kNdcMax = 32767;
constexpr int kMaxCells = 16384;   // cell array entries read or written in one call

// Input device classes (function 33).
enum InputClass { kLocatorClass = 1, kValuatorClass = 2, kChoiceClass = 3, kStringClass = 4 };

// The colours a GSX driver starts with: 0 black, 1 red, 2 green, 3 blue,
// 4 cyan, 5 yellow, 6 magenta, 7 and up white. RGB in thousandths.
constexpr std::array<std::array<int, 3>, 8> kDefaultColours{{
    {0, 0, 0}, {1000, 0, 0}, {0, 1000, 0}, {0, 0, 1000},
    {0, 1000, 1000}, {1000, 1000, 0}, {1000, 0, 1000}, {1000, 1000, 1000},
}};

std::int16_t signedWord(std::uint16_t value) { return static_cast<std::int16_t>(value); }

std::uint8_t toByte(int thousandths)
{
    return static_cast<std::uint8_t>(std::lround(std::clamp(thousandths, 0, 1000) * 255.0 / 1000.0));
}

} // namespace

/// One call's arrays. Counts the outputs written, for CONTRL[2] and [4].
struct GsxEngine::Call {
    cpm::IZ80Memory& memory;
    std::uint16_t contrl;
    std::uint16_t intin;
    std::uint16_t ptsin;
    std::uint16_t intout;
    std::uint16_t ptsout;
    int function{0};
    int nptsin{0};
    int nintin{0};
    int special{0};
    int nptsout{0};
    int nintout{0};

    int contrlWord(int i) const { return signedWord(memory.readWord(static_cast<std::uint16_t>(contrl + 2 * i))); }
    int intIn(int i) const { return signedWord(memory.readWord(static_cast<std::uint16_t>(intin + 2 * i))); }
    /// For Open Workstation, whose INTIN may be shorter. Functions with a
    /// fixed number of inputs read them without looking at the count, which
    /// some programs (DR Graph) leave at 0.
    int intIn(int i, int fallback) const { return i < nintin ? intIn(i) : fallback; }
    int ptsInX(int i) const { return signedWord(memory.readWord(static_cast<std::uint16_t>(ptsin + 4 * i))); }
    int ptsInY(int i) const { return signedWord(memory.readWord(static_cast<std::uint16_t>(ptsin + 4 * i + 2))); }

    void setIntOut(int i, int value)
    {
        memory.writeWord(static_cast<std::uint16_t>(intout + 2 * i), static_cast<std::uint16_t>(value));
        nintout = std::max(nintout, i + 1);
    }
    void setContrl(int i, int value)
    {
        memory.writeWord(static_cast<std::uint16_t>(contrl + 2 * i), static_cast<std::uint16_t>(value));
    }
    void setPtsOut(int i, int x, int y)
    {
        memory.writeWord(static_cast<std::uint16_t>(ptsout + 4 * i), static_cast<std::uint16_t>(x));
        memory.writeWord(static_cast<std::uint16_t>(ptsout + 4 * i + 2), static_cast<std::uint16_t>(y));
        nptsout = std::max(nptsout, i + 1);
    }
};

GsxEngine::GsxEngine(IGsxDevice& device, IGsxPointer* pointer)
    : device_(device)
    , pointer_(pointer)
{
    resetAttributes();
}

void GsxEngine::resetAttributes()
{
    for (int i = 0; i < kColours; ++i) {
        requested_[i] = kDefaultColours[std::min(i, 7)];
        palette_[i] = Rgb{toByte(requested_[i][0]), toByte(requested_[i][1]), toByte(requested_[i][2])};
    }
    lineColour_ = markerColour_ = textColour_ = fillColour_ = 1;
    lineType_ = 1;
    lineWidth_ = 1;
    markerType_ = 3;
    markerHeight_ = kDefaultMarkerHeight;
    textHeight_ = kDefaultCellHeight;
    textAngle_ = 0;
    fillInterior_ = Interior::Hollow;
    fillIndex_ = 1;
    writeMode_ = WriteMode::Replace;
}

// ── Coordinates ──

Point GsxEngine::toDevice(int x, int y) const
{
    const double maxX = device_.width() - 1;
    const double maxY = device_.height() - 1;
    return Point{static_cast<int>(std::lround(x * maxX / kNdcMax)),
                 static_cast<int>(std::lround(maxY - y * maxY / kNdcMax))};
}

int GsxEngine::toDeviceX(int size) const
{
    return static_cast<int>(std::lround(size * (device_.width() - 1.0) / kNdcMax));
}

int GsxEngine::toDeviceY(int size) const
{
    return static_cast<int>(std::lround(size * (device_.height() - 1.0) / kNdcMax));
}

int GsxEngine::toNdcX(int pixels) const
{
    return static_cast<int>(std::lround(pixels * double(kNdcMax) / (device_.width() - 1)));
}

int GsxEngine::toNdcY(int pixels) const
{
    return static_cast<int>(std::lround(pixels * double(kNdcMax) / (device_.height() - 1)));
}

Rgb GsxEngine::colour(int index) const
{
    return palette_[std::clamp(index, 0, kColours - 1)];
}

namespace {
int validColour(int index) { return index >= 0 && index < GsxEngine::kColours ? index : 1; }
int validLineType(int type) { return type >= 1 && type <= kLineTypes ? type : 1; }
int validMarkerType(int type) { return type >= 1 && type <= kMarkerTypes ? type : 3; }
Interior validInterior(int value) { return value >= 0 && value <= 3 ? static_cast<Interior>(value) : Interior::Hollow; }
int validFillIndex(Interior interior, int index)
{
    const int count = interior == Interior::Hatch ? kFillHatches : kFillPatterns;
    return index >= 1 && index <= count ? index : 1;
}
}

// ── The call ──

void GsxEngine::call(std::uint16_t parameterBlock, cpm::IBdosServices& memory)
{
    Call c{memory,
           memory.readWord(parameterBlock),
           memory.readWord(static_cast<std::uint16_t>(parameterBlock + 2)),
           memory.readWord(static_cast<std::uint16_t>(parameterBlock + 4)),
           memory.readWord(static_cast<std::uint16_t>(parameterBlock + 6)),
           memory.readWord(static_cast<std::uint16_t>(parameterBlock + 8))};
    c.function = c.contrlWord(0);
    c.nptsin = std::clamp(c.contrlWord(1), 0, kMaxCount);
    c.nintin = std::clamp(c.contrlWord(3), 0, kMaxCount);
    c.special = c.contrlWord(5);

    auto points = [&]() {
        std::vector<Point> result;
        result.reserve(static_cast<std::size_t>(c.nptsin));
        for (int i = 0; i < c.nptsin; ++i) {
            result.push_back(toDevice(c.ptsInX(i), c.ptsInY(i)));
        }
        return result;
    };

    switch (c.function) {
    case kOpenWorkstation:
        openWorkstation(c);
        break;
    case kCloseWorkstation:
        device_.update();
        open_ = false;
        break;
    case kClearWorkstation:
        device_.clear(palette_[0]);
        break;
    case kUpdateWorkstation:
        device_.update();
        break;
    case kEscape:
        escape(c, memory);
        break;
    case kPolyline:
        if (c.nptsin >= 2) {
            drawPolyline(points(), LineStyle{colour(lineColour_), lineType_, lineWidth_});
        }
        break;
    case kPolymarker:
        drawMarkers(points());
        break;
    case kText:
        if (c.nptsin >= 1) {
            drawText(c, toDevice(c.ptsInX(0), c.ptsInY(0)), 0, c.nintin);
        }
        break;
    case kFilledArea:
        if (c.nptsin >= 3) {
            drawFilled(points());
        }
        break;
    case kCellArray:
        drawCellArray(c);
        break;
    case kGdp:
        drawGdp(c);
        break;
    case kTextHeight: {
        // The height asked for is the character cell's: DR Draw sizes its
        // menu boxes so that a cell as wide as the font at that height fits.
        // (Taking it as the height of capitals made the text too wide.)
        const int cell = std::clamp(toDeviceY(c.nptsin >= 1 ? c.ptsInY(0) : 0), kMinCellHeight, kMaxCellHeight);
        textHeight_ = cell;
        const TextSize size = device_.textSize(cell);
        c.setPtsOut(0, toNdcX(size.charWidth), toNdcY(cell));
        c.setPtsOut(1, toNdcX(size.cellWidth), toNdcY(size.cellHeight));
        break;
    }
    case kTextDirection:
        textAngle_ = ((c.intIn(0) % 3600) + 3600) % 3600;
        c.setIntOut(0, textAngle_);
        break;
    case kSetColour: {
        const int index = c.intIn(0);
        if (index >= 0 && index < kColours) {
            for (int i = 0; i < 3; ++i) {
                requested_[index][i] = std::clamp(c.intIn(i + 1), 0, 1000);
            }
            palette_[index] = Rgb{toByte(requested_[index][0]), toByte(requested_[index][1]),
                                  toByte(requested_[index][2])};
        }
        break;
    }
    case kLineType:
        lineType_ = validLineType(c.intIn(0));
        c.setIntOut(0, lineType_);
        break;
    case kLineWidth:
        lineWidth_ = std::clamp(toDeviceX(c.nptsin >= 1 ? c.ptsInX(0) : 0), 1, kMaxLineWidth);
        c.setPtsOut(0, toNdcX(lineWidth_), 0);
        break;
    case kLineColour:
        lineColour_ = validColour(c.intIn(0));
        c.setIntOut(0, lineColour_);
        break;
    case kMarkerType:
        markerType_ = validMarkerType(c.intIn(0));
        c.setIntOut(0, markerType_);
        break;
    case kMarkerHeight:
        markerHeight_ = std::clamp(toDeviceY(c.nptsin >= 1 ? c.ptsInY(0) : 0), kMinMarkerHeight, kMaxMarkerHeight);
        c.setPtsOut(0, toNdcX(markerHeight_), toNdcY(markerHeight_));
        break;
    case kMarkerColour:
        markerColour_ = validColour(c.intIn(0));
        c.setIntOut(0, markerColour_);
        break;
    case kTextFont:
        c.setIntOut(0, 1);   // one font
        break;
    case kTextColour:
        textColour_ = validColour(c.intIn(0));
        c.setIntOut(0, textColour_);
        break;
    case kFillInterior:
        fillInterior_ = validInterior(c.intIn(0));
        fillIndex_ = validFillIndex(fillInterior_, fillIndex_);
        c.setIntOut(0, static_cast<int>(fillInterior_));
        break;
    case kFillIndex:
        fillIndex_ = validFillIndex(fillInterior_, c.intIn(0));
        c.setIntOut(0, fillIndex_);
        break;
    case kFillColour:
        fillColour_ = validColour(c.intIn(0));
        c.setIntOut(0, fillColour_);
        break;
    case kInquireColour: {
        const int index = c.intIn(0);
        if (index >= 0 && index < kColours) {
            c.setIntOut(0, index);
            const bool realized = c.intIn(1) != 0;
            for (int i = 0; i < 3; ++i) {
                const std::uint8_t byte = i == 0 ? palette_[index].r : i == 1 ? palette_[index].g : palette_[index].b;
                c.setIntOut(i + 1, realized ? static_cast<int>(std::lround(byte * 1000.0 / 255.0)) : requested_[index][i]);
            }
        }
        break;
    }
    case kWriteMode: {
        const int mode = c.intIn(0);
        writeMode_ = mode >= 1 && mode <= 4 ? static_cast<WriteMode>(mode) : WriteMode::Replace;
        c.setIntOut(0, static_cast<int>(writeMode_));
        break;
    }
    case kInquireCellArray:
        inquireCellArray(c);
        break;
    case kReadLocator:
        readLocator(c, memory);
        break;
    case kReadValuator:
        readValuator(c, memory);
        break;
    case kReadChoice:
        readChoice(c, memory);
        break;
    case kReadString:
        readString(c, memory);
        break;
    case kInputMode: {
        // INTIN[0] the device class (1 locator, 2 valuator, 3 choice,
        // 4 string), INTIN[1] the mode (1 request, 2 sample).
        const int inputClass = c.intIn(0);
        const int mode = c.intIn(1) == 2 ? 2 : 1;
        if (inputClass >= kLocatorClass && inputClass <= kStringClass) {
            sampleMode_[static_cast<std::size_t>(inputClass)] = mode == 2;
        }
        c.setIntOut(0, mode);
        break;
    }
    default:
        // Anything unknown: nothing returned, which programs take as not supported.
        break;
    }

    memory.writeWord(static_cast<std::uint16_t>(c.contrl + 4), static_cast<std::uint16_t>(c.nptsout));
    memory.writeWord(static_cast<std::uint16_t>(c.contrl + 8), static_cast<std::uint16_t>(c.nintout));
}

void GsxEngine::escape(Call& c, cpm::IBdosServices& services)
{
    // Text screen escapes, as VT100 sequences on the console. On a machine
    // with one screen they shared it with the graphics; here the graphics
    // have their own panel, so entering and leaving graphics mode (2 and 3)
    // change nothing.
    auto moveTo = [&](int row, int column) {
        cursorRow_ = std::clamp(row, 1, kTextRows);
        cursorColumn_ = std::clamp(column, 1, kTextColumns);
        services.consoleWrite("\x1b[" + std::to_string(cursorRow_) + ";" + std::to_string(cursorColumn_) + "H");
    };
    switch (c.special) {
    case 1:   // text screen size
        c.setIntOut(0, kTextRows);
        c.setIntOut(1, kTextColumns);
        break;
    case 4: moveTo(cursorRow_ - 1, cursorColumn_); break;   // cursor up
    case 5: moveTo(cursorRow_ + 1, cursorColumn_); break;   // down
    case 6: moveTo(cursorRow_, cursorColumn_ + 1); break;   // right
    case 7: moveTo(cursorRow_, cursorColumn_ - 1); break;   // left
    case 8: moveTo(1, 1); break;                            // home
    case 9: services.consoleWrite("\x1b[J"); break;         // clear to the end of the screen
    case 10: services.consoleWrite("\x1b[K"); break;        // clear to the end of the line
    case 11: moveTo(c.intIn(0), c.intIn(1)); break;   // row, column
    case 12: {                                              // text at the cursor
        std::string text;
        for (int i = 0; i < c.nintin; ++i) {
            const char ch = static_cast<char>(c.intIn(i) & 0xFF);
            text.push_back(ch >= 0x20 && ch != 0x7F ? ch : ' ');
        }
        services.consoleWrite(text);
        cursorColumn_ = std::min(cursorColumn_ + c.nintin, kTextColumns);
        break;
    }
    case 13: services.consoleWrite("\x1b[7m"); break;       // reverse video on
    case 14: services.consoleWrite("\x1b[27m"); break;      // off
    case 15:                                                // where the cursor is
        c.setIntOut(0, cursorRow_);
        c.setIntOut(1, cursorColumn_);
        break;
    case 16:                                                // a tablet or mouse?
        c.setIntOut(0, pointer_ ? 1 : 0);
        break;
    case 18:                                                // show the graphics cursor
        if (c.nptsin >= 1) {
            locator_ = toDevice(c.ptsInX(0), c.ptsInY(0));
        }
        device_.setCursor(locator_);
        break;
    case 19:                                                // hide it
        device_.setCursor(std::nullopt);
        break;
    default:
        // 2, 3: graphics and text mode; 17 hard copy: nothing to do, so
        // nothing returned.
        break;
    }
}

// ── Locator input (function 28) ──
//
// The locator is a graphics cursor moved with the cursor keys (VT100 arrows,
// or WordStar's ^E ^X ^S ^D), as most GSX-80 drivers did, and with the
// pointer when there is one. Any other key, or a click, ends a request.
// The key is returned in INTOUT[0]; mouse buttons as 32 (left) and 33
// (right), as in GEM.

namespace {
constexpr int kLocatorStep = 8;   // pixels per cursor key
constexpr int kEscKey = 0x1B;
}

std::optional<GsxEngine::Key> GsxEngine::readKey(cpm::IBdosServices& services, bool wait)
{
    if (!wait && !services.consoleKeyAvailable()) {
        return std::nullopt;
    }
    const std::optional<std::uint8_t> first = services.consoleReadKey();
    if (!first) {
        return std::nullopt;
    }
    Key key{Key::Kind::Char, *first, std::string(1, static_cast<char>(*first))};
    // Reads the next byte of an escape sequence; the terminal sends them at once.
    auto next = [&]() -> std::optional<std::uint8_t> {
        if (!services.consoleKeyAvailable()) {
            return std::nullopt;
        }
        const std::optional<std::uint8_t> byte = services.consoleReadKey();
        if (byte) {
            key.raw.push_back(static_cast<char>(*byte));
        }
        return byte;
    };
    switch (*first) {
    case 0x05: key.kind = Key::Kind::Up; break;      // ^E
    case 0x18: key.kind = Key::Kind::Down; break;    // ^X
    case 0x13: key.kind = Key::Kind::Left; break;    // ^S
    case 0x04: key.kind = Key::Kind::Right; break;   // ^D
    case kEscKey: {
        // ESC [ A (or ESC O A) for the arrows, ESC [ 5 ~ and ESC [ 6 ~ for Page Up and Down.
        const std::optional<std::uint8_t> second = next();
        if (second != '[' && second != 'O') {
            break;
        }
        switch (next().value_or(0)) {
        case 'A': key.kind = Key::Kind::Up; break;
        case 'B': key.kind = Key::Kind::Down; break;
        case 'C': key.kind = Key::Kind::Right; break;
        case 'D': key.kind = Key::Kind::Left; break;
        case '5':
            if (next() == '~') {
                key.kind = Key::Kind::PageUp;
            }
            break;
        case '6':
            if (next() == '~') {
                key.kind = Key::Kind::PageDown;
            }
            break;
        default:
            break;
        }
        break;
    }
    default:
        break;
    }
    return key;
}

void GsxEngine::unreadKey(cpm::IBdosServices& services, const Key& key)
{
    for (auto it = key.raw.rbegin(); it != key.raw.rend(); ++it) {
        services.consoleUnreadKey(static_cast<std::uint8_t>(*it));
    }
}

std::optional<int> GsxEngine::locatorKey(const Key& key)
{
    int dx = 0;
    int dy = 0;
    switch (key.kind) {
    case Key::Kind::Up: dy = -1; break;
    case Key::Kind::Down: dy = 1; break;
    case Key::Kind::Left: dx = -1; break;
    case Key::Kind::Right: dx = 1; break;
    case Key::Kind::PageUp:
    case Key::Kind::PageDown:
        return std::nullopt;   // not the locator's
    case Key::Kind::Char:
        return key.ch;
    }
    locator_.x = std::clamp(locator_.x + dx * kLocatorStep, 0, device_.width() - 1);
    locator_.y = std::clamp(locator_.y + dy * kLocatorStep, 0, device_.height() - 1);
    device_.setCursor(locator_);
    return std::nullopt;
}

void GsxEngine::readLocator(Call& c, cpm::IBdosServices& services)
{
    if (c.nptsin >= 1) {
        const Point start = toDevice(c.ptsInX(0), c.ptsInY(0));
        locator_ = Point{std::clamp(start.x, 0, device_.width() - 1), std::clamp(start.y, 0, device_.height() - 1)};
    }
    auto answer = [&](std::optional<int> terminator) {
        c.setPtsOut(0, std::lround(locator_.x * double(kNdcMax) / (device_.width() - 1)),
                    std::lround((device_.height() - 1 - locator_.y) * double(kNdcMax) / (device_.height() - 1)));
        if (terminator) {
            c.setIntOut(0, *terminator);
        }
    };

    if (sampleMode_[kLocatorClass]) {
        // As in GEM: a point only if it moved, a key or click only if there was one.
        // Programs handle a move and ignore a key returned with it (DR Draw), so a
        // key that comes with a move is held back for the next sample.
        if (pendingKey_) {
            c.setIntOut(0, *std::exchange(pendingKey_, std::nullopt));
            return;
        }
        const Point start = locator_;
        std::optional<int> terminator;
        if (pointer_) {
            if (const std::optional<Point> p = pointer_->pointerPosition()) {
                locator_ = *p;
            }
            if (const std::optional<IGsxPointer::Press> press = pointer_->takePointerPress()) {
                locator_ = press->position;
                terminator = 31 + press->button;
            }
        }
        while (!terminator) {
            const std::optional<Key> key = readKey(services, false);
            if (!key) {
                break;
            }
            terminator = locatorKey(*key);
        }
        if (locator_ != start) {
            pendingKey_ = terminator;
            answer(std::nullopt);
        } else if (terminator) {
            c.setIntOut(0, *terminator);
        }
        return;
    }

    // Request: wait for a key or click.
    device_.setCursor(locator_);
    std::optional<int> terminator;
    std::optional<Point> lastPointer;
    while (!terminator) {
        if (!pointer_) {
            // Keys only: wait for each one.
            const std::optional<Key> key = readKey(services, true);
            if (!key) {
                break;   // no more input: the run ends
            }
            terminator = locatorKey(*key);
            continue;
        }
        if (const std::optional<IGsxPointer::Press> press = pointer_->takePointerPress()) {
            locator_ = press->position;
            terminator = 31 + press->button;
            break;
        }
        const std::optional<Point> p = pointer_->pointerPosition();
        if (p && p != lastPointer) {
            lastPointer = p;
            locator_ = *p;
            device_.setCursor(locator_);
        }
        if (const std::optional<Key> key = readKey(services, false)) {
            terminator = locatorKey(*key);
            continue;
        }
        if (services.stopRequested()) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    device_.setCursor(std::nullopt);
    if (terminator) {
        answer(terminator);
    }
}

void GsxEngine::readValuator(Call& c, cpm::IBdosServices& services)
{
    // INTIN[0] the device, INTIN[1] the value to start from. The arrow keys
    // change it by 1, Page Up and Page Down by 10; in request mode Return
    // (or any other key) ends.
    auto step = [](const Key& key) {
        switch (key.kind) {
        case Key::Kind::Up: return 1;
        case Key::Kind::Down: return -1;
        case Key::Kind::PageUp: return 10;
        case Key::Kind::PageDown: return -10;
        default: return 0;
        }
    };
    int value = c.intIn(1);
    auto change = [&](int by) { value = std::clamp(value + by, -32768, 32767); };
    if (sampleMode_[kValuatorClass]) {
        bool changed = false;
        while (const std::optional<Key> key = readKey(services, false)) {
            if (const int by = step(*key)) {
                change(by);
                changed = true;
            } else {
                unreadKey(services, *key);   // the program's, such as ESC
                break;
            }
        }
        if (changed) {
            c.setIntOut(0, value);
        }
        return;
    }
    while (const std::optional<Key> key = readKey(services, true)) {
        if (const int by = step(*key)) {
            change(by);
        } else if (key->kind == Key::Kind::Char) {
            c.setIntOut(0, value);
            return;
        }
    }
}

void GsxEngine::readChoice(Call& c, cpm::IBdosServices& services)
{
    // INTIN[0] the device. Keys 1 to 9 are choices 1 to 9, and 0 is choice 10.
    auto choiceOf = [](const Key& key) -> std::optional<int> {
        if (key.kind != Key::Kind::Char || key.ch < '0' || key.ch > '9') {
            return std::nullopt;
        }
        return key.ch == '0' ? 10 : key.ch - '0';
    };
    if (sampleMode_[kChoiceClass]) {
        if (const std::optional<Key> key = readKey(services, false)) {
            if (const std::optional<int> choice = choiceOf(*key)) {
                c.setIntOut(0, *choice);
            } else {
                unreadKey(services, *key);
            }
        }
        return;
    }
    while (const std::optional<Key> key = readKey(services, true)) {
        if (const std::optional<int> choice = choiceOf(*key)) {
            c.setIntOut(0, *choice);
            return;
        }
    }
}

void GsxEngine::readString(Call& c, cpm::IBdosServices& services)
{
    // INTIN[0] the device, INTIN[1] the longest string, INTIN[2] echo (1) or
    // not (0). The string is typed in the console terminal and echoed there,
    // not at the echo position in PTSIN: the text screen is the terminal.
    const int longest = std::clamp(std::abs(c.intIn(1)), 0, kMaxCount);
    const bool echo = c.intIn(2) != 0;
    std::string text;
    auto add = [&](std::uint8_t ch) {
        text.push_back(static_cast<char>(ch));
        if (echo) {
            services.consoleWrite(std::string(1, static_cast<char>(ch)));
            cursorColumn_ = std::min(cursorColumn_ + 1, kTextColumns);
        }
    };
    auto printable = [](const Key& key) { return key.kind == Key::Kind::Char && key.ch >= 0x20 && key.ch < 0x7F; };
    if (sampleMode_[kStringClass]) {
        // What has been typed since the last sample.
        while (static_cast<int>(text.size()) < longest) {
            const std::optional<Key> key = readKey(services, false);
            if (!key) {
                break;
            }
            if (!printable(*key)) {
                unreadKey(services, *key);
                break;
            }
            add(key->ch);
        }
    } else {
        // A line, ended by Return or when it is full; Backspace and Delete edit it.
        while (static_cast<int>(text.size()) < longest) {
            const std::optional<Key> key = readKey(services, true);
            if (!key) {
                return;   // no more input: the run ends
            }
            if (key->kind != Key::Kind::Char) {
                continue;
            }
            if (key->ch == '\r' || key->ch == '\n') {
                break;
            }
            if (key->ch == 0x08 || key->ch == 0x7F) {
                if (!text.empty()) {
                    text.pop_back();
                    if (echo) {
                        services.consoleWrite("\b \b");
                        cursorColumn_ = std::max(cursorColumn_ - 1, 1);
                    }
                }
                continue;
            }
            if (printable(*key)) {
                add(key->ch);
            }
        }
    }
    for (std::size_t i = 0; i < text.size(); ++i) {
        c.setIntOut(static_cast<int>(i), static_cast<std::uint8_t>(text[i]));
    }
}

// ── Cell arrays ──

namespace {

/// The device pixels a cell array covers: PTSIN[0] and [1] are opposite corners.
struct CellArea {
    int left, top, width, height;
};

} // namespace

void GsxEngine::drawCellArray(Call& c)
{
    // CONTRL[5] the length of a row in INTIN, [6] the cells used in each row,
    // [7] the number of rows, [8] the write mode. INTIN holds colour indices,
    // row by row from the top.
    if (c.nptsin < 2) {
        return;
    }
    const Point a = toDevice(c.ptsInX(0), c.ptsInY(0));
    const Point b = toDevice(c.ptsInX(1), c.ptsInY(1));
    const CellArea area{std::min(a.x, b.x), std::min(a.y, b.y), std::abs(b.x - a.x) + 1, std::abs(b.y - a.y) + 1};
    const int rowLength = c.contrlWord(5);
    const int columns = c.contrlWord(6);
    const int rows = c.contrlWord(7);
    if (rowLength < 1 || columns < 1 || columns > rowLength || rows < 1 || rowLength * rows > kMaxCells) {
        // Nothing usable: outline the area, as GSX drivers without cell arrays did.
        drawPolyline({a, {b.x, a.y}, b, {a.x, b.y}, a}, LineStyle{colour(lineColour_), 1, 1});
        return;
    }
    const int requestedMode = c.contrlWord(8);
    const WriteMode mode = requestedMode >= 1 && requestedMode <= 4 ? static_cast<WriteMode>(requestedMode) : writeMode_;
    for (int row = 0; row < rows; ++row) {
        const int y0 = area.top + area.height * row / rows;
        const int y1 = area.top + area.height * (row + 1) / rows;
        if (y1 == y0) {
            continue;
        }
        // Cells of one colour next to each other are filled as one rectangle.
        for (int column = 0; column < columns;) {
            const int index = c.intIn(row * rowLength + column);
            int end = column + 1;
            while (end < columns && c.intIn(row * rowLength + end) == index) {
                ++end;
            }
            const int x0 = area.left + area.width * column / columns;
            const int x1 = area.left + area.width * end / columns;
            // Colour 0 is the background, as a pattern's 0 bits are: transparent
            // mode leaves those cells alone, and erase mode paints only those.
            const bool background = validColour(index) == 0;
            if (x1 > x0 && !(mode == WriteMode::Transparent && background)
                && !(mode == WriteMode::Erase && !background)) {
                device_.fillPolygon({{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}},
                                    FillStyle{colour(validColour(index)), Interior::Solid, 1},
                                    mode == WriteMode::Erase ? WriteMode::Replace : mode, palette_[0]);
            }
            column = end;
        }
    }
}

void GsxEngine::inquireCellArray(Call& c)
{
    // CONTRL[5] the length of a row in INTOUT, [6] the number of rows. Returns
    // the colour index at the centre of each cell (-1 when no palette entry
    // has that colour), the cells used per row and the rows in CONTRL[7] and
    // [8], and in [9] whether any cell was -1.
    if (c.nptsin < 2) {
        return;
    }
    const Point a = toDevice(c.ptsInX(0), c.ptsInY(0));
    const Point b = toDevice(c.ptsInX(1), c.ptsInY(1));
    const CellArea area{std::min(a.x, b.x), std::min(a.y, b.y), std::abs(b.x - a.x) + 1, std::abs(b.y - a.y) + 1};
    const int rowLength = c.contrlWord(5);
    const int rows = std::min(c.contrlWord(6), area.height);
    const int columns = std::min(rowLength, area.width);
    if (rowLength < 1 || rows < 1 || rowLength * rows > kMaxCells) {
        return;
    }
    bool invalid = false;
    for (int row = 0; row < rows; ++row) {
        const int y = area.top + (2 * row + 1) * area.height / (2 * rows);
        for (int column = 0; column < columns; ++column) {
            const int x = area.left + (2 * column + 1) * area.width / (2 * columns);
            int index = -1;
            if (const std::optional<Rgb> rgb = device_.pixel(Point{x, y})) {
                for (int i = 0; i < kColours; ++i) {
                    if (palette_[i] == *rgb) {
                        index = i;
                        break;
                    }
                }
            }
            invalid = invalid || index < 0;
            c.setIntOut(row * rowLength + column, index);
        }
    }
    c.setContrl(7, columns);
    c.setContrl(8, rows);
    c.setContrl(9, invalid ? 1 : 0);
}

void GsxEngine::openWorkstation(Call& c)
{
    const int deviceNumber = c.intIn(0, 1);
    if (deviceNumber < 1 || deviceNumber > 9) {
        return;   // only a screen; no values returned means it failed
    }
    resetAttributes();
    lineType_ = validLineType(c.intIn(1, 1));
    lineColour_ = validColour(c.intIn(2, 1));
    markerType_ = validMarkerType(c.intIn(3, 3));
    markerColour_ = validColour(c.intIn(4, 1));
    // INTIN[5] is the text font: there is one.
    textColour_ = validColour(c.intIn(6, 1));
    fillInterior_ = validInterior(c.intIn(7, 0));
    fillIndex_ = validFillIndex(fillInterior_, c.intIn(8, 1));
    fillColour_ = validColour(c.intIn(9, 1));
    open_ = true;
    device_.clear(palette_[0]);
    writeWorkstationInfo(c);
}

void GsxEngine::writeWorkstationInfo(Call& c)
{
    // INTOUT: what the device can do (layout as in GEM's v_opnwk).
    const std::array<int, 45> info{
        device_.width() - 1, device_.height() - 1,
        0,                                        // exact scaling
        device_.pixelWidthUm(), device_.pixelHeightUm(),
        0,                                        // character heights: continuous
        kLineTypes,
        0,                                        // line widths: continuous
        kMarkerTypes,
        0,                                        // marker heights: continuous
        1,                                        // fonts
        kFillPatterns, kFillHatches,
        kColours,                                 // colours at once
        kGdpCount,
        kBar, kArc, kPie, kCircle, kGdpText, -1, -1, -1, -1, -1,
        3, 0, 3, 3, 2, -1, -1, -1, -1, -1,        // GDP attributes: fill, line, fill, fill, text
        1,                                        // colour
        1,                                        // text rotation
        1,                                        // area fill
        1,                                        // cell arrays
        0,                                        // palette: any RGB colour
        1, 1, 1, 1,                               // locators, valuators, choice, string devices
        2,                                        // input and output
    };
    for (std::size_t i = 0; i < info.size(); ++i) {
        c.setIntOut(static_cast<int>(i), info[i]);
    }
    // PTSOUT: smallest and largest text, line width and marker height.
    const TextSize minText = device_.textSize(kMinCellHeight);
    const TextSize maxText = device_.textSize(kMaxCellHeight);
    c.setPtsOut(0, toNdcX(minText.charWidth), toNdcY(kMinCellHeight));
    c.setPtsOut(1, toNdcX(maxText.charWidth), toNdcY(kMaxCellHeight));
    c.setPtsOut(2, toNdcX(1), 0);
    c.setPtsOut(3, toNdcX(kMaxLineWidth), 0);
    c.setPtsOut(4, 0, toNdcY(kMinMarkerHeight));
    c.setPtsOut(5, 0, toNdcY(kMaxMarkerHeight));
}

// ── Drawing ──

void GsxEngine::drawPolyline(const std::vector<Point>& points, const LineStyle& style)
{
    device_.polyline(points, style, writeMode_, palette_[0]);
}

void GsxEngine::drawFilled(const std::vector<Point>& points)
{
    device_.fillPolygon(points, FillStyle{colour(fillColour_), fillInterior_, fillIndex_}, writeMode_, palette_[0]);
    if (fillInterior_ == Interior::Hollow) {
        std::vector<Point> outline = points;
        outline.push_back(points.front());
        drawPolyline(outline, LineStyle{colour(fillColour_), 1, 1});
    }
}

void GsxEngine::drawMarkers(const std::vector<Point>& points)
{
    const LineStyle style{colour(markerColour_), 1, 1};
    const int h = markerHeight_ / 2;
    const int d = static_cast<int>(std::lround(h * 0.7071));   // the asterisk's diagonals
    for (const Point& p : points) {
        switch (markerType_) {
        case 1:   // dot
            drawPolyline({p, p}, style);
            break;
        case 2:   // plus
            drawPolyline({{p.x - h, p.y}, {p.x + h, p.y}}, style);
            drawPolyline({{p.x, p.y - h}, {p.x, p.y + h}}, style);
            break;
        case 3:   // asterisk
            drawPolyline({{p.x - h, p.y}, {p.x + h, p.y}}, style);
            drawPolyline({{p.x, p.y - h}, {p.x, p.y + h}}, style);
            drawPolyline({{p.x - d, p.y - d}, {p.x + d, p.y + d}}, style);
            drawPolyline({{p.x - d, p.y + d}, {p.x + d, p.y - d}}, style);
            break;
        case 4:   // circle
            drawPolyline(arcPoints(p, h, 0, 3600), style);
            break;
        default:  // diagonal cross
            drawPolyline({{p.x - h, p.y - h}, {p.x + h, p.y + h}}, style);
            drawPolyline({{p.x - h, p.y + h}, {p.x + h, p.y - h}}, style);
            break;
        }
    }
}

void GsxEngine::drawText(Call& c, Point position, int firstChar, int count)
{
    std::string text;
    for (int i = firstChar; i < firstChar + count && i < c.nintin; ++i) {
        text.push_back(static_cast<char>(c.intIn(i) & 0xFF));
    }
    if (!text.empty()) {
        device_.text(position, text, TextStyle{colour(textColour_), textHeight_, textAngle_}, writeMode_, palette_[0]);
    }
}

std::vector<Point> GsxEngine::arcPoints(Point centre, int radius, int startAngle, int endAngle) const
{
    // Angles in tenths of a degree, anticlockwise from 3 o'clock. Pixels may
    // not be square: the radius is horizontal pixels.
    const double ry = radius * double(device_.pixelWidthUm()) / device_.pixelHeightUm();
    int start = ((startAngle % 3600) + 3600) % 3600;
    int end = ((endAngle % 3600) + 3600) % 3600;
    if (end <= start) {
        end += 3600;
    }
    const double span = (end - start) * std::numbers::pi / 1800.0;
    const int segments = std::clamp(static_cast<int>(radius * span / 3.0) + 1, 4, 720);
    std::vector<Point> result;
    result.reserve(static_cast<std::size_t>(segments) + 1);
    for (int i = 0; i <= segments; ++i) {
        const double a = start * std::numbers::pi / 1800.0 + span * i / segments;
        result.push_back(Point{centre.x + static_cast<int>(std::lround(radius * std::cos(a))),
                               centre.y - static_cast<int>(std::lround(ry * std::sin(a)))});
    }
    return result;
}

void GsxEngine::drawGdp(Call& c)
{
    if (c.nptsin < 1) {
        return;
    }
    const Point first = toDevice(c.ptsInX(0), c.ptsInY(0));
    auto radiusFrom = [&](int index) { return std::abs(toDeviceX(c.ptsInX(std::min(index, c.nptsin - 1)))); };
    switch (c.special) {
    case kBar:
        if (c.nptsin >= 2) {
            const Point b = toDevice(c.ptsInX(1), c.ptsInY(1));
            drawFilled({first, {b.x, first.y}, b, {first.x, b.y}});
        }
        break;
    case kArc:
        drawPolyline(arcPoints(first, radiusFrom(3), c.intIn(0), c.intIn(1)),
                     LineStyle{colour(lineColour_), lineType_, lineWidth_});
        break;
    case kPie: {
        std::vector<Point> pie{first};
        const std::vector<Point> arc = arcPoints(first, radiusFrom(3), c.intIn(0), c.intIn(1));
        pie.insert(pie.end(), arc.begin(), arc.end());
        drawFilled(pie);
        break;
    }
    case kCircle: {
        // GSX-80 programs (DR Draw, GSXTEST) send 4 points: centre, a point on the rim
        // twice, and the radius in the 4th; GEM's v_circle sends 3, the radius in the 3rd.
        std::vector<Point> circle = arcPoints(first, radiusFrom(c.nptsin >= 4 ? 3 : 2), 0, 3600);
        circle.pop_back();   // the last point is the first again
        drawFilled(circle);
        break;
    }
    case kGdpText:
        drawText(c, first, 0, c.nintin);
        break;
    default:
        break;
    }
}

// ── Patterns ──

std::uint16_t linePattern(int type)
{
    switch (type) {
    case 2: return 0xFFF0;   // long dash
    case 3: return 0xC0C0;   // dotted
    case 4: return 0xFF18;   // dash-dot
    case 5: return 0xFF00;   // dashed
    case 6: return 0xF191;   // dash-dot-dot
    default: return 0xFFFF;  // solid
    }
}

std::array<std::uint16_t, 16> fillPattern(Interior interior, int index)
{
    std::array<std::uint16_t, 16> rows{};
    auto repeat4 = [&](std::uint16_t a, std::uint16_t b, std::uint16_t c, std::uint16_t d) {
        for (int i = 0; i < 16; i += 4) {
            rows[i] = a; rows[i + 1] = b; rows[i + 2] = c; rows[i + 3] = d;
        }
    };
    switch (interior) {
    case Interior::Hollow:
        break;   // all 0: the background colour in Replace mode
    case Interior::Solid:
        rows.fill(0xFFFF);
        break;
    case Interior::Pattern:
        // Grey levels from light to dark.
        switch (index) {
        case 1: repeat4(0x8888, 0x0000, 0x2222, 0x0000); break;   // 1/8
        case 2: repeat4(0x8888, 0x2222, 0x8888, 0x2222); break;   // 1/4
        case 3: repeat4(0xAAAA, 0x5555, 0xAAAA, 0x5555); break;   // 1/2
        case 4: repeat4(0xAAAA, 0xDDDD, 0xAAAA, 0x7777); break;   // 5/8
        case 5: repeat4(0x7777, 0xDDDD, 0x7777, 0xDDDD); break;   // 3/4
        default: repeat4(0x7777, 0xFFFF, 0xDDDD, 0xFFFF); break;  // 7/8
        }
        break;
    case Interior::Hatch:
        for (int y = 0; y < 16; ++y) {
            std::uint16_t row = 0;
            for (int x = 0; x < 16; ++x) {
                bool on = false;
                switch (index) {
                case 1: on = (x + y) % 8 == 0; break;                      // diagonal /
                case 2: on = (x - y + 16) % 8 == 0; break;                 // diagonal \.
                case 3: on = (x + y) % 8 == 0 || (x - y + 16) % 8 == 0; break;   // diagonal cross
                case 4: on = y % 8 == 0; break;                            // horizontal
                case 5: on = x % 8 == 0; break;                            // vertical
                default: on = x % 8 == 0 || y % 8 == 0; break;             // grid
                }
                if (on) {
                    row = static_cast<std::uint16_t>(row | (0x8000 >> x));
                }
            }
            rows[y] = row;
        }
        break;
    }
    return rows;
}

// ── The BDOS extension ──

std::uint16_t GsxExtension::bdosCall(std::uint8_t /*function*/, std::uint16_t de, cpm::IBdosServices& services)
{
    engine_.call(de, services);
    return 0;
}

void GsxExtension::programStarting(cpm::IZ80Memory& memory)
{
    skipGengrafLoader(memory);
}

bool skipGengrafLoader(cpm::IZ80Memory& memory)
{
    // GENGRAF's loader starts with JP 0106h. After loading GSX it moves a
    // copy loop to the top of memory and starts it with this sequence, which
    // holds the address of the program behind the loader:
    //   LXI H,program / POP D / PUSH D / MOV A,E / SUB L / MOV C,A /
    //   MOV A,D / SBB H / MOV B,A / LXI D,0100h / JMP 0103h (a RET)
    constexpr std::uint16_t kStart = 0x0100;
    if (memory.read(kStart) != 0xC3 || memory.readWord(kStart + 1) != 0x0106) {
        return false;
    }
    static constexpr std::array<std::uint8_t, 14> kTail{
        0xD1, 0xD5, 0x7B, 0x95, 0x4F, 0x7A, 0x9C, 0x47, 0x11, 0x00, 0x01, 0xC3, 0x03, 0x01};
    static constexpr std::string_view kGsxSys = "GSX     SYS";
    const std::uint16_t top = memory.readWord(0x0006);   // the BDOS, or the lowest RSX
    for (std::uint16_t at = 0x0106; at < 0x0800; ++at) {
        if (memory.read(at) != 0x21) {
            continue;
        }
        bool match = true;
        for (std::size_t i = 0; i < kTail.size() && match; ++i) {
            match = memory.read(static_cast<std::uint16_t>(at + 3 + i)) == kTail[i];
        }
        if (!match) {
            continue;
        }
        const std::uint16_t program = memory.readWord(static_cast<std::uint16_t>(at + 1));
        if (program <= at || program >= top) {
            return false;
        }
        bool namesGsx = false;   // the loader asks for GSX.SYS
        for (std::uint16_t p = kStart; p + kGsxSys.size() <= program && !namesGsx; ++p) {
            namesGsx = true;
            for (std::size_t i = 0; i < kGsxSys.size() && namesGsx; ++i) {
                namesGsx = memory.read(static_cast<std::uint16_t>(p + i)) == static_cast<std::uint8_t>(kGsxSys[i]);
            }
        }
        if (!namesGsx) {
            return false;
        }
        for (std::uint16_t from = program; from < top; ++from) {
            memory.write(static_cast<std::uint16_t>(kStart + (from - program)), memory.read(from));
        }
        return true;
    }
    return false;
}

// ── Recording device ──

namespace {
std::string describe(Rgb c)
{
    return std::to_string(c.r) + "," + std::to_string(c.g) + "," + std::to_string(c.b);
}
std::string describe(const std::vector<Point>& points)
{
    std::string text = std::to_string(points.size());
    for (const Point& p : points) {
        text += " (" + std::to_string(p.x) + "," + std::to_string(p.y) + ")";
    }
    return text;
}
}

void RecordingGsxDevice::clear(Rgb background)
{
    calls.push_back("clear " + describe(background));
}

void RecordingGsxDevice::polyline(const std::vector<Point>& points, const LineStyle& style, WriteMode mode, Rgb)
{
    calls.push_back("polyline " + describe(points) + " colour=" + describe(style.colour) + " type="
                    + std::to_string(style.type) + " width=" + std::to_string(style.width)
                    + " mode=" + std::to_string(static_cast<int>(mode)));
}

void RecordingGsxDevice::fillPolygon(const std::vector<Point>& points, const FillStyle& style, WriteMode mode, Rgb)
{
    calls.push_back("fill " + describe(points) + " colour=" + describe(style.colour) + " interior="
                    + std::to_string(static_cast<int>(style.interior)) + " index=" + std::to_string(style.index)
                    + " mode=" + std::to_string(static_cast<int>(mode)));
}

void RecordingGsxDevice::text(Point position, const std::string& text, const TextStyle& style, WriteMode mode, Rgb)
{
    calls.push_back("text (" + std::to_string(position.x) + "," + std::to_string(position.y) + ") \"" + text
                    + "\" colour=" + describe(style.colour) + " height=" + std::to_string(style.height)
                    + " angle=" + std::to_string(style.angle) + " mode=" + std::to_string(static_cast<int>(mode)));
}

TextSize RecordingGsxDevice::textSize(int cellHeight) const
{
    // An 8x8 font in a cell of 8x(cellHeight), as on many CP/M machines.
    const int charHeight = cellHeight * 3 / 4;
    return TextSize{cellHeight / 2, charHeight, cellHeight / 2, cellHeight};
}

} // namespace comal::gsx
