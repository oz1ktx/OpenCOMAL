// gsx-render: run a CP/M GSX program without the IDE and save its screen.
//
//   gsx-render [-2] [-t] PROGRAM.COM KEYS OUT.png [ARGS]
//
// KEYS are typed into the program (\r for Return, \e for Escape); the run
// ends when the program waits for more, or has polled for a key 100000 times
// after the last one. The program runs as CP/M 3 (BDOS 12
// reports 3.1) unless -2 is given, because programs such as GSXTEST busy-wait
// for keys under CP/M 2.2. Console output goes to stdout; -t traces BDOS and
// BIOS calls to stderr.

#include "comal_gsx.h"
#include "comal_gsx_raster.h"

#include <QGuiApplication>
#include <QStringList>
#include <algorithm>
#include <cstdio>
#include <iostream>

namespace {

/// The keys to type, and the end of the run once they are used up.
class Keyboard final : public comal::cpm::IConsoleInput, public comal::cpm::IExecutionControl {
public:
    explicit Keyboard(const QString& keys) : keys_(keys.toLatin1()) {}

    bool keyAvailable() override
    {
        if (next_ < keys_.size())
            return true;
        ++idlePolls_;
        return false;
    }
    std::optional<std::uint8_t> readKey() override
    {
        if (next_ >= keys_.size())
            return std::nullopt;   // a program that waits for a key ends the run
        return static_cast<std::uint8_t>(keys_[next_++]);
    }
    bool stopRequested() const override { return idlePolls_ > kMaxIdlePolls; }
    bool shouldPause(std::uint16_t, int) override { return false; }
    void waitUntilResumed(std::uint16_t, int, const comal::cpm::Z80DebugSnapshot&) override {}

private:
    static constexpr int kMaxIdlePolls = 100000;
    QByteArray keys_;
    qsizetype next_{0};
    int idlePolls_{0};
};

/// With -t: each GSX call's CONTRL array, before and after.
class TracingGsx final : public comal::cpm::IBdosExtension {
public:
    explicit TracingGsx(comal::gsx::GsxExtension& gsx) : gsx_(gsx) {}
    bool handlesBdosFunction(std::uint8_t function) const override { return gsx_.handlesBdosFunction(function); }
    void programStarting(comal::cpm::IZ80Memory& memory) override { gsx_.programStarting(memory); }
    std::uint16_t bdosCall(std::uint8_t function, std::uint16_t de, comal::cpm::IBdosServices& memory) override
    {
        const std::uint16_t contrl = memory.readWord(de);
        const std::uint16_t intin = memory.readWord(static_cast<std::uint16_t>(de + 2));
        const std::uint16_t ptsin = memory.readWord(static_cast<std::uint16_t>(de + 4));
        auto word = [&](std::uint16_t base, int i) {
            return static_cast<std::int16_t>(memory.readWord(static_cast<std::uint16_t>(base + 2 * i)));
        };
        std::fprintf(stderr, "[gsx %2d special=%d ptsin=%d intin=%d:", word(contrl, 0), word(contrl, 5),
                     word(contrl, 1), word(contrl, 3));
        for (int i = 0; i < std::min<int>(word(contrl, 3), 12); ++i)
            std::fprintf(stderr, " %d", word(intin, i));
        std::fprintf(stderr, " |");
        for (int i = 0; i < std::min<int>(word(contrl, 1), 6); ++i)
            std::fprintf(stderr, " (%d,%d)", word(ptsin, 2 * i), word(ptsin, 2 * i + 1));
        const std::uint16_t result = gsx_.bdosCall(function, de, memory);
        std::fprintf(stderr, " -> ptsout=%d intout=%d]\n", word(contrl, 2), word(contrl, 4));
        return result;
    }

private:
    comal::gsx::GsxExtension& gsx_;
};

} // namespace

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    QStringList args = app.arguments().mid(1);
    bool cpm3 = true;
    bool trace = false;
    while (!args.isEmpty() && (args.front() == QLatin1String("-2") || args.front() == QLatin1String("-t"))) {
        (args.front() == QLatin1String("-2") ? cpm3 : trace) = args.front() == QLatin1String("-t");
        args.removeFirst();
    }
    if (args.size() < 3) {
        std::cerr << "usage: gsx-render [-2] [-t] PROGRAM.COM KEYS OUT.png [ARGS]\n";
        return 2;
    }
    QString keys = args[1];
    keys.replace(QLatin1String("\\r"), QLatin1String("\r")).replace(QLatin1String("\\e"), QLatin1String("\x1b"));

    comal::gsx::RasterGsxDevice device;
    comal::gsx::GsxExtension gsx(device);
    comal::cpm::RunRequest request;
    request.programPath = args[0];
    Keyboard keyboard(keys);
    request.consoleInputSource = &keyboard;
    request.executionControl = &keyboard;
    request.commandTail = args.mid(3).join(QLatin1Char(' '));
    TracingGsx tracingGsx(gsx);
    request.bdosExtensions = {trace ? static_cast<comal::cpm::IBdosExtension*>(&tracingGsx) : &gsx};
    request.maxInstructions = 0;
    request.cpmVersion = cpm3 ? 0x31 : 0x22;
    if (trace) {
        request.bdosTrace = [](const comal::cpm::BdosTraceEvent& ev) {
            std::fprintf(stderr, "[bdos %3d DE=%04X from %04X -> HL=%04X%s %s]\n", ev.function, ev.de,
                         ev.callerAddress, ev.result, ev.supported ? "" : " UNSUPPORTED", ev.detail.c_str());
        };
        request.biosTrace = [](const comal::cpm::BiosTraceEvent& ev) {
            std::fprintf(stderr, "[bios %2d from %04X -> A=%02X]\n", ev.function, ev.callerAddress, ev.a);
        };
    }
    request.consoleOutputSink = [](const std::string& text) { std::cout << text << std::flush; };

    const comal::cpm::RunResult result = comal::cpm::Z80CpmBackend().run(request);
    if (!device.frame().save(args[2])) {
        std::cerr << "cannot write " << args[2].toStdString() << "\n";
        return 1;
    }
    if (!result.ok) {
        std::cerr << "\n" << result.errorMessage.toStdString() << "\n";
        return 1;
    }
    return 0;
}
