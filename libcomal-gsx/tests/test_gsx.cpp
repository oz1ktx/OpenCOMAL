// GSX engine, GENGRAF loader skip, and John Elliott's GSXTEST run on the
// raster device.

#include "comal_gsx.h"
#include "comal_gsx_raster.h"

#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <array>
#include <cmath>
#include <utility>
#include <iostream>
#include <string>

using namespace comal::gsx;
namespace cpm = comal::cpm;

namespace {

int gPassed = 0;
int gFailed = 0;

#define TEST(name) do { std::cout << "  " #name "... "; std::cout.flush(); } while (0)
#define PASS() do { std::cout << "OK\n"; ++gPassed; } while (0)
#define FAIL(msg) do { std::cout << "FAIL: " << msg << "\n"; ++gFailed; } while (0)
#define ASSERT_TRUE(cond, msg) do { if (!(cond)) { FAIL(msg); return; } } while (0)

const QString kGsxTest = QStringLiteral(OPENCOMAL_SOURCE_DIR "/tests/cpm/gsx/GSXTEST.COM");

class Memory final : public cpm::IBdosServices {
public:
    std::uint8_t read(std::uint16_t address) const override { return bytes[address]; }
    void write(std::uint16_t address, std::uint8_t value) override { bytes[address] = value; }
    void consoleWrite(const std::string& text) override { console += text; }
    bool consoleKeyAvailable() override { return !keys.empty(); }
    std::optional<std::uint8_t> consoleReadKey() override
    {
        if (keys.empty())
            return std::nullopt;
        const auto key = static_cast<std::uint8_t>(keys.front());
        keys.erase(0, 1);
        return key;
    }
    void consoleUnreadKey(std::uint8_t key) override { keys.insert(keys.begin(), static_cast<char>(key)); }
    bool stopRequested() override { return false; }
    std::array<std::uint8_t, 65536> bytes{};
    std::string console;
    std::string keys;   // typed at the console
};

/// A mouse that has been clicked once.
class Pointer final : public IGsxPointer {
public:
    std::optional<Point> pointerPosition() override { return Point{100, 50}; }
    std::optional<Press> takePointerPress() override { return std::exchange(press, std::nullopt); }
    std::optional<Press> press;
};

/// A parameter block and its arrays at fixed addresses, as a program sets them up.
struct Arrays {
    static constexpr std::uint16_t kBlock = 0x1000, kContrl = 0x1010, kIntin = 0x1100, kPtsin = 0x1300,
                                   kIntout = 0x1500, kPtsout = 0x1700;
    Memory& m;
    explicit Arrays(Memory& memory) : m(memory)
    {
        const std::uint16_t addresses[] = {kContrl, kIntin, kPtsin, kIntout, kPtsout};
        for (int i = 0; i < 5; ++i) {
            m.writeWord(static_cast<std::uint16_t>(kBlock + 2 * i), addresses[i]);
        }
    }
    void call(GsxEngine& engine, int function, const std::vector<int>& intin,
              const std::vector<std::pair<int, int>>& ptsin, int special = 0)
    {
        m.writeWord(kContrl, static_cast<std::uint16_t>(function));
        m.writeWord(kContrl + 2, static_cast<std::uint16_t>(ptsin.size()));
        m.writeWord(kContrl + 6, static_cast<std::uint16_t>(intin.size()));
        m.writeWord(kContrl + 10, static_cast<std::uint16_t>(special));
        for (std::size_t i = 0; i < intin.size(); ++i) {
            m.writeWord(static_cast<std::uint16_t>(kIntin + 2 * i), static_cast<std::uint16_t>(intin[i]));
        }
        for (std::size_t i = 0; i < ptsin.size(); ++i) {
            m.writeWord(static_cast<std::uint16_t>(kPtsin + 4 * i), static_cast<std::uint16_t>(ptsin[i].first));
            m.writeWord(static_cast<std::uint16_t>(kPtsin + 4 * i + 2), static_cast<std::uint16_t>(ptsin[i].second));
        }
        engine.call(kBlock, m);
    }
    int nptsout() const { return m.readWord(kContrl + 4); }
    int nintout() const { return m.readWord(kContrl + 8); }
    int ptsoutX(int i) const { return static_cast<std::int16_t>(m.readWord(static_cast<std::uint16_t>(kPtsout + 4 * i))); }
    int ptsoutY(int i) const { return static_cast<std::int16_t>(m.readWord(static_cast<std::uint16_t>(kPtsout + 4 * i + 2))); }
    int intout(int i) const { return static_cast<std::int16_t>(m.readWord(static_cast<std::uint16_t>(kIntout + 2 * i))); }
};

void test_open_workstation_reports_device()
{
    TEST(open_workstation_reports_device);
    Memory memory;
    RecordingGsxDevice device;
    GsxEngine engine(device);
    Arrays a(memory);
    a.call(engine, 1, {1, 1, 7, 1, 7, 1, 7, 1, 1, 7}, {});
    ASSERT_TRUE(engine.isOpen(), "workstation not open");
    ASSERT_TRUE(a.nintout() == 45 && a.nptsout() == 6, "Open Workstation must return 45 integers and 6 points");
    ASSERT_TRUE(a.intout(0) == 639 && a.intout(1) == 399, "device size should be 640x400");
    ASSERT_TRUE(a.intout(13) == 16, "16 colours");
    ASSERT_TRUE(device.calls.size() == 1 && device.calls[0] == "clear 0,0,0", "open must clear to colour 0");

    a.call(engine, 1, {21}, {});
    ASSERT_TRUE(a.nintout() == 0, "a printer (21) is not available");
    PASS();
}

void test_coordinates_and_attributes()
{
    TEST(coordinates_and_attributes);
    Memory memory;
    RecordingGsxDevice device;
    GsxEngine engine(device);
    Arrays a(memory);
    a.call(engine, 1, {1}, {});
    a.call(engine, 17, {3}, {});          // line colour blue
    a.call(engine, 15, {5}, {});          // dashed
    a.call(engine, 6, {}, {{0, 0}, {32767, 32767}});
    ASSERT_TRUE(device.calls.back() == "polyline 2 (0,399) (639,0) colour=0,0,255 type=5 width=1 mode=1",
                "unexpected " + device.calls.back());

    a.call(engine, 14, {3, 500, 250, 1000}, {});   // blue becomes a purple
    a.call(engine, 26, {3, 0}, {});
    ASSERT_TRUE(a.nintout() == 4 && a.intout(1) == 500 && a.intout(2) == 250, "inquire colour returns what was set");
    a.call(engine, 32, {3}, {});          // XOR
    a.call(engine, 6, {}, {{0, 0}, {32767, 0}});
    ASSERT_TRUE(device.calls.back().find("colour=128,64,255") != std::string::npos
                    && device.calls.back().find("mode=3") != std::string::npos,
                "palette and write mode not used: " + device.calls.back());
    PASS();
}

void test_fills_and_primitives()
{
    TEST(fills_and_primitives);
    Memory memory;
    RecordingGsxDevice device;
    GsxEngine engine(device);
    Arrays a(memory);
    a.call(engine, 1, {1}, {});
    a.call(engine, 23, {1}, {});          // solid
    a.call(engine, 25, {2}, {});          // green
    a.call(engine, 11, {}, {{0, 0}, {16383, 16383}}, 1);   // bar
    ASSERT_TRUE(device.calls.back() == "fill 4 (0,399) (319,399) (319,200) (0,200) colour=0,255,0 interior=1 index=1 mode=1",
                "bar: " + device.calls.back());
    a.call(engine, 23, {0}, {});          // hollow: interior, then the outline
    a.call(engine, 11, {}, {{16384, 16384}, {0, 0}, {3277, 0}}, 4);   // circle, radius 64 pixels
    ASSERT_TRUE(device.calls.back().rfind("polyline", 0) == 0, "hollow fill needs an outline");
    ASSERT_TRUE(device.calls[device.calls.size() - 2].rfind("fill ", 0) == 0, "circle not filled");
    // GSX-80's form (DR Draw): centre, the rim point twice, the radius in the 4th point.
    const std::string gemCircle = device.calls[device.calls.size() - 2];
    a.call(engine, 11, {}, {{16384, 16384}, {19661, 16384}, {19661, 16384}, {3277, 0}}, 4);
    ASSERT_TRUE(device.calls[device.calls.size() - 2] == gemCircle, "4-point circle: " + device.calls[device.calls.size() - 2]);
    a.call(engine, 8, {'H', 'i'}, {{100, 200}});
    ASSERT_TRUE(device.calls.back().rfind("text (2,397) \"Hi\"", 0) == 0, "text: " + device.calls.back());
    PASS();
}

void test_text_screen_escapes()
{
    TEST(text_screen_escapes);
    Memory memory;
    RecordingGsxDevice device;
    GsxEngine engine(device);
    Arrays a(memory);
    a.call(engine, 1, {1}, {});
    a.call(engine, 5, {}, {}, 1);                       // text screen size
    ASSERT_TRUE(a.nintout() == 2 && a.intout(0) == 24 && a.intout(1) == 80, "text screen should be 24x80");
    a.call(engine, 5, {}, {}, 8);                       // home
    a.call(engine, 5, {}, {}, 9);                       // clear to the end of the screen
    a.call(engine, 5, {5, 23}, {}, 11);                 // row 5, column 23
    a.call(engine, 5, {}, {}, 13);                      // reverse video
    a.call(engine, 5, {'M', 'E', 'N', 'U'}, {}, 12);
    a.call(engine, 5, {}, {}, 14);
    ASSERT_TRUE(memory.console == "\x1b[1;1H\x1b[J\x1b[5;23H\x1b[7mMENU\x1b[27m",
                "unexpected console text: " + memory.console);
    a.call(engine, 5, {}, {}, 15);                      // where is the cursor?
    ASSERT_TRUE(a.intout(0) == 5 && a.intout(1) == 27, "cursor position not tracked");
    PASS();
}

void test_locator_input()
{
    TEST(locator_input);
    Memory memory;
    RecordingGsxDevice device;
    GsxEngine engine(device);
    Arrays a(memory);
    a.call(engine, 1, {1}, {});
    ASSERT_TRUE(a.intout(40) == 1, "the screen should report one locator");

    // Request mode, keys only: two right arrows and one up from the centre, then X.
    memory.keys = "\x1b[C\x1b[C\x1b[AX";
    a.call(engine, 28, {1}, {{16384, 16384}});
    ASSERT_TRUE(a.nptsout() == 1 && a.nintout() == 1 && a.intout(0) == 'X', "request must return a point and the key");
    // Start (320, 199) in pixels, moved 16 right and 8 up.
    ASSERT_TRUE(a.ptsoutX(0) == std::lround(336 * 32767.0 / 639) && a.ptsoutY(0) == std::lround((399 - 191) * 32767.0 / 399),
                "locator moved to " + std::to_string(a.ptsoutX(0)) + "," + std::to_string(a.ptsoutY(0)));
    ASSERT_TRUE(memory.keys.empty(), "all keys used");

    // No keys left: the request gives up and returns nothing (the run ends).
    a.call(engine, 28, {1}, {{0, 0}});
    ASSERT_TRUE(a.nptsout() == 0 && a.nintout() == 0, "a request without input returns nothing");

    // Sample mode returns at once, as in GEM: a point only if it moved, a key only if typed.
    a.call(engine, 33, {1, 2}, {});
    ASSERT_TRUE(a.intout(0) == 2, "sample mode not set");
    a.call(engine, 28, {1}, {{0, 0}});
    ASSERT_TRUE(a.nptsout() == 0 && a.nintout() == 0, "a sample without input returns nothing");
    memory.keys = "!";
    a.call(engine, 28, {1}, {{0, 0}});
    ASSERT_TRUE(a.nptsout() == 0 && a.nintout() == 1 && a.intout(0) == '!', "a sample with a key returns only the key");
    memory.keys = "\x1b[C";
    a.call(engine, 28, {1}, {{0, 0}});
    ASSERT_TRUE(a.nptsout() == 1 && a.nintout() == 0, "a sample after an arrow key returns only the point");

    // With a pointer, a click ends a request where it was clicked.
    Pointer pointer;
    pointer.press = IGsxPointer::Press{1, Point{639, 0}};
    GsxEngine mouseEngine(device, &pointer);
    a.call(mouseEngine, 1, {1}, {});
    a.call(mouseEngine, 28, {1}, {{0, 0}});
    ASSERT_TRUE(a.intout(0) == 32 && a.ptsoutX(0) == 32767 && a.ptsoutY(0) == 32767,
                "a left click should end the request at the top right");
    // Sample mode: a click away from the start is reported as a move, then as the key.
    a.call(mouseEngine, 33, {1, 2}, {});
    pointer.press = IGsxPointer::Press{2, Point{100, 50}};
    a.call(mouseEngine, 28, {1}, {{0, 0}});
    ASSERT_TRUE(a.nptsout() == 1 && a.nintout() == 0, "the move comes first");
    a.call(mouseEngine, 28, {1}, {{0, 0}});
    ASSERT_TRUE(a.nptsout() == 0 && a.nintout() == 1 && a.intout(0) == 33, "then the right click");
    a.call(mouseEngine, 5, {}, {}, 16);
    ASSERT_TRUE(a.intout(0) == 1, "escape 16 should report the mouse");
    PASS();
}

void test_other_input_devices()
{
    TEST(other_input_devices);
    Memory memory;
    RecordingGsxDevice device;
    GsxEngine engine(device);
    Arrays a(memory);
    a.call(engine, 1, {1}, {});
    ASSERT_TRUE(a.intout(38) == 1 && a.intout(41) == 1 && a.intout(42) == 1 && a.intout(43) == 1,
                "cell arrays, a valuator, a choice and a string device should be reported");

    // Valuator, request: Page Up +10, Up +1, Down twice -2, then Return.
    memory.keys = "\x1b[5~\x1b[A\x1b[B\x1b[B\r";
    a.call(engine, 29, {1, 100}, {});
    ASSERT_TRUE(a.nintout() == 1 && a.intout(0) == 109, "valuator: " + std::to_string(a.intout(0)));
    ASSERT_TRUE(memory.keys.empty(), "valuator keys used");
    // Sample: Page Down -10; the ESC after it is the program's and is given back.
    a.call(engine, 33, {2, 2}, {});
    memory.keys = "\x1b[6~\x1b";
    a.call(engine, 29, {1, 50}, {});
    ASSERT_TRUE(a.nintout() == 1 && a.intout(0) == 40, "valuator sample: " + std::to_string(a.intout(0)));
    ASSERT_TRUE(memory.keys == "\x1b", "ESC should be left for the program");
    a.call(engine, 29, {1, 50}, {});
    ASSERT_TRUE(a.nintout() == 0 && memory.keys == "\x1b", "an unchanged valuator returns nothing");

    // Choice, request: other keys are ignored, 3 is choice 3.
    memory.keys = "x3";
    a.call(engine, 30, {1}, {});
    ASSERT_TRUE(a.nintout() == 1 && a.intout(0) == 3, "choice 3");
    a.call(engine, 33, {3, 2}, {});
    memory.keys = "0";
    a.call(engine, 30, {1}, {});
    ASSERT_TRUE(a.nintout() == 1 && a.intout(0) == 10, "key 0 should be choice 10");
    memory.keys = "\x1b";
    a.call(engine, 30, {1}, {});
    ASSERT_TRUE(a.nintout() == 0 && memory.keys == "\x1b", "a sample leaves other keys for the program");

    // String, request with echo: Delete edits, Return ends.
    memory.keys = "Hix\x7f!\r";
    memory.console.clear();
    a.call(engine, 31, {1, 20, 1}, {});
    ASSERT_TRUE(a.nintout() == 3 && a.intout(0) == 'H' && a.intout(1) == 'i' && a.intout(2) == '!',
                "string should be Hi!, " + std::to_string(a.nintout()) + " characters");
    ASSERT_TRUE(memory.console == "Hix\b \b!", "echo: " + memory.console);
    // Full after the longest length; the rest stays typed.
    memory.keys = "abc";
    a.call(engine, 31, {1, 2, 0}, {});
    ASSERT_TRUE(a.nintout() == 2 && a.intout(1) == 'b' && memory.keys == "c", "a full string ends");
    // Sample: what was typed, up to a key that is not text.
    a.call(engine, 33, {4, 2}, {});
    memory.keys = "ok\x1b";
    a.call(engine, 31, {1, 20, 0}, {});
    ASSERT_TRUE(a.nintout() == 2 && a.intout(0) == 'o' && memory.keys == "\x1b", "string sample");
    PASS();
}

void test_cell_arrays()
{
    TEST(cell_arrays);
    Memory memory;
    RasterGsxDevice device;
    GsxEngine engine(device);
    Arrays a(memory);
    a.call(engine, 1, {1}, {});
    // 2 x 2 cells over the whole screen, top row first: red green / blue cyan.
    memory.writeWord(Arrays::kContrl + 12, 2);   // cells used per row
    memory.writeWord(Arrays::kContrl + 14, 2);   // rows
    memory.writeWord(Arrays::kContrl + 16, 1);   // replace
    a.call(engine, 10, {1, 2, 3, 4}, {{0, 0}, {32767, 32767}}, 2);
    const Rgb red{255, 0, 0}, green{0, 255, 0}, blue{0, 0, 255}, cyan{0, 255, 255};
    const std::optional<Rgb> topLeft = device.pixel({10, 10});
    const std::optional<Rgb> topRight = device.pixel({630, 10});
    const std::optional<Rgb> bottomLeft = device.pixel({10, 390});
    const std::optional<Rgb> bottomRight = device.pixel({630, 390});
    ASSERT_TRUE(topLeft == red && topRight == green, "top row should be red, green");
    ASSERT_TRUE(bottomLeft == blue && bottomRight == cyan, "bottom row should be blue, cyan");
    ASSERT_TRUE(device.pixel(Point{319, 199}) == red && device.pixel(Point{320, 200}) == cyan,
                "cells should meet in the middle");

    // Read it back.
    memory.writeWord(Arrays::kContrl + 12, 2);   // rows
    a.call(engine, 27, {}, {{0, 0}, {32767, 32767}}, 2);
    ASSERT_TRUE(a.nintout() == 4 && a.intout(0) == 1 && a.intout(1) == 2 && a.intout(2) == 3 && a.intout(3) == 4,
                "read back " + std::to_string(a.intout(0)) + " " + std::to_string(a.intout(1)) + " "
                    + std::to_string(a.intout(2)) + " " + std::to_string(a.intout(3)));
    ASSERT_TRUE(memory.readWord(Arrays::kContrl + 14) == 2 && memory.readWord(Arrays::kContrl + 16) == 2
                    && memory.readWord(Arrays::kContrl + 18) == 0,
                "cells used, rows and the invalid flag");
    PASS();
}

QByteArray readGsxTest()
{
    QFile file(kGsxTest);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

void test_gengraf_loader_is_skipped()
{
    TEST(gengraf_loader_is_skipped);
    const QByteArray program = readGsxTest();
    ASSERT_TRUE(program.size() > 0x380, "GSXTEST.COM is missing");
    Memory memory;
    memory.writeWord(0x0006, 0xF000);
    for (int i = 0; i < program.size(); ++i) {
        memory.bytes[0x100 + i] = static_cast<std::uint8_t>(program[i]);
    }
    ASSERT_TRUE(skipGengrafLoader(memory), "GENGRAF loader not recognized");
    for (int i = 0; i < 16; ++i) {
        ASSERT_TRUE(memory.bytes[0x100 + i] == static_cast<std::uint8_t>(program[0x380 + i]),
                    "the program was not moved down to 0100h");
    }
    ASSERT_TRUE(!skipGengrafLoader(memory), "a program without the loader must be left alone");
    PASS();
}

cpm::RunResult runGsxTest(GsxExtension& gsx, const QString& keys)
{
    cpm::RunRequest request;
    request.programPath = kGsxTest;
    request.consoleInput = keys;   // the run ends when GSXTEST waits for more
    request.bdosExtensions = {&gsx};
    request.maxInstructions = 200'000'000;
    // Under CP/M 2.2 GSXTEST polls for keys forever; under CP/M 3 it waits
    // with BDOS 6 (E=FDh), and the run ends when the keys are used up.
    request.cpmVersion = 0x31;
    return cpm::Z80CpmBackend().run(request);
}

void test_gsxtest_draws_background()
{
    TEST(gsxtest_draws_background);
    RasterGsxDevice device;
    GsxExtension gsx(device);
    const cpm::RunResult result = runGsxTest(gsx, QStringLiteral("X"));   // Test background
    if (!result.ok) std::cout << result.z80RuntimeOutput.right(600).toStdString() << "\n";
    ASSERT_TRUE(result.ok, "run failed: " + result.errorMessage.toStdString());
    ASSERT_TRUE(!result.z80RuntimeOutput.contains(QStringLiteral("Failed to open")),
                "GSXTEST could not open the workstation");
    const QImage frame = device.frame();
    // Four quadrants, clockwise from top left: green, blue, red, black.
    auto at = [&](int x, int y) { return frame.pixel(x, y) & 0xFFFFFF; };
    ASSERT_TRUE(at(160, 100) == 0x00FF00, "top left should be green");
    ASSERT_TRUE(at(480, 100) == 0x0000FF, "top right should be blue");
    ASSERT_TRUE(at(480, 300) == 0xFF0000, "bottom right should be red");
    ASSERT_TRUE(at(160, 300) == 0x000000, "bottom left should be black");
    PASS();
}

void test_gsxtest_line_and_text_tests_draw()
{
    TEST(gsxtest_line_and_text_tests_draw);
    RecordingGsxDevice device;
    GsxExtension gsx(device);
    // Line test 2, back to the menu, text test 2, back, fill test 2.
    const cpm::RunResult result = runGsxTest(gsx, QStringLiteral("L2 MT2 MF2"));
    ASSERT_TRUE(result.ok, "run failed: " + result.errorMessage.toStdString());
    int lines = 0, texts = 0, fills = 0;
    for (const std::string& call : device.calls) {
        lines += call.rfind("polyline", 0) == 0;
        texts += call.rfind("text", 0) == 0;
        fills += call.rfind("fill", 0) == 0;
    }
    ASSERT_TRUE(lines >= 64 && texts >= 8 && fills >= 64,
                "too little drawn: " + std::to_string(lines) + " lines, " + std::to_string(texts) + " texts, "
                    + std::to_string(fills) + " fills");
    PASS();
}

} // namespace

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);   // fonts, for the raster device's text
    std::cout << "Running GSX tests\n";
    test_open_workstation_reports_device();
    test_coordinates_and_attributes();
    test_fills_and_primitives();
    test_text_screen_escapes();
    test_locator_input();
    test_other_input_devices();
    test_cell_arrays();
    test_gengraf_loader_is_skipped();
    test_gsxtest_draws_background();
    test_gsxtest_line_and_text_tests_draw();
    std::cout << gPassed << " passed, " << gFailed << " failed\n";
    return gFailed == 0 ? 0 : 1;
}
