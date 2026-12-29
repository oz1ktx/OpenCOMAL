// gsx-render: run a CP/M GSX program without the IDE and save its screen.
//
//   gsx-render [-2] PROGRAM.COM KEYS OUT.png [ARGS]
//
// KEYS are typed into the program (\r for Return, \e for Escape); the run
// ends when the program waits for more. The program runs as CP/M 3 (BDOS 12
// reports 3.1) unless -2 is given, because programs such as GSXTEST busy-wait
// for keys under CP/M 2.2. Console output goes to stdout.

#include "comal_gsx.h"
#include "comal_gsx_raster.h"

#include <QGuiApplication>
#include <QStringList>
#include <iostream>

int main(int argc, char** argv)
{
    QGuiApplication app(argc, argv);
    QStringList args = app.arguments().mid(1);
    bool cpm3 = true;
    if (!args.isEmpty() && args.front() == QLatin1String("-2")) {
        cpm3 = false;
        args.removeFirst();
    }
    if (args.size() < 3) {
        std::cerr << "usage: gsx-render [-2] PROGRAM.COM KEYS OUT.png [ARGS]\n";
        return 2;
    }
    QString keys = args[1];
    keys.replace(QLatin1String("\\r"), QLatin1String("\r")).replace(QLatin1String("\\e"), QLatin1String("\x1b"));

    comal::gsx::RasterGsxDevice device;
    comal::gsx::GsxExtension gsx(device);
    comal::cpm::RunRequest request;
    request.programPath = args[0];
    request.consoleInput = keys;
    request.commandTail = args.mid(3).join(QLatin1Char(' '));
    request.bdosExtensions = {&gsx};
    request.maxInstructions = 0;
    request.cpmVersion = cpm3 ? 0x31 : 0x22;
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
