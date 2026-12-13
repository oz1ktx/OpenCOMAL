// End-to-end check of the Z80 console in the IDE: keys typed into the
// console terminal widget reach a running CP/M program (BBC BASIC) through
// DirectCommandPanel::programKeys -> RunWorker (IConsoleInput) -> BDOS,
// and the program's output comes back. Runs on the offscreen platform.

#include "direct_command_panel.h"
#include "run_worker.h"

#include <qtermwidget.h>

#include <QApplication>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QTest>

#include <functional>
#include <iostream>

#ifndef OPENCOMAL_SOURCE_DIR
#error OPENCOMAL_SOURCE_DIR must be defined for test fixtures.
#endif

namespace {

int gFailed = 0;

void check(bool condition, const char* what)
{
    std::cout << "  " << what << "... " << (condition ? "OK" : "FAIL") << "\n";
    if (!condition) {
        ++gFailed;
    }
}

bool waitFor(const std::function<bool()>& condition, int timeoutMs = 10000)
{
    QElapsedTimer timer;
    timer.start();
    while (!condition()) {
        if (timer.elapsed() > timeoutMs) {
            return false;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return true;
}

struct Session {
    DirectCommandPanel panel;
    RunWorker worker;
    QString output;
    QTemporaryDir driveDir;
    bool finished{false};

    Session()
    {
        QObject::connect(&panel, &DirectCommandPanel::programKeys, &worker, [this](const QByteArray& keys) {
            if (worker.isRunning()) {
                worker.provideZ80Keys(keys);
            }
        });
        QObject::connect(&worker, &RunWorker::z80RuntimeOutput, &panel, [this](const QString& text) {
            output += text;
            panel.appendOutput(text);
        }, Qt::QueuedConnection);
        QObject::connect(&worker, &RunWorker::finished, &panel, [this] { finished = true; }, Qt::QueuedConnection);
        QObject::connect(&worker, &RunWorker::errorOccurred, &panel, [this] { finished = true; }, Qt::QueuedConnection);

        panel.resize(640, 400);
        panel.show();
    }

    ~Session()
    {
        worker.requestStop();
        worker.wait(5000);
    }

    void start()
    {
        worker.setLanguage(LanguageId::Z80Assembly);
        worker.setProgramPath(QStringLiteral(OPENCOMAL_SOURCE_DIR "/tests/cpm/bbcbasic/BBCBASIC.COM"));
        worker.setCpmDrivePath(driveDir.path());
        worker.setSource(QString());
        panel.setProgramKeyboard(true);
        worker.start();
    }

    QWidget* keyboardTarget()
    {
        auto* terminal = panel.findChild<QTermWidget*>();
        return terminal && terminal->focusProxy() ? terminal->focusProxy() : terminal;
    }

    void type(const QString& text)
    {
        QTest::keyClicks(keyboardTarget(), text);
    }

    void press(Qt::Key key)
    {
        QTest::keyClick(keyboardTarget(), key);
    }
};

} // namespace

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    std::cout << "Running Z80 terminal keyboard tests\n";

    {
        Session s;
        s.start();
        check(waitFor([&] { return s.output.contains(QStringLiteral("\n>")); }), "BBC BASIC shows its prompt");

        s.type(QStringLiteral("PRINT 6*7"));
        s.press(Qt::Key_Return);
        check(waitFor([&] { return s.output.contains(QStringLiteral("42")); }), "typed statement is executed");

        s.type(QStringLiteral("PRINT 15"));
        s.press(Qt::Key_Backspace);
        s.type(QStringLiteral("6"));
        s.press(Qt::Key_Return);
        check(waitFor([&] { return s.output.contains(QStringLiteral("16")); }), "Backspace edits the line");

        s.type(QStringLiteral("*BYE"));
        s.press(Qt::Key_Return);
        check(waitFor([&] { return s.finished; }), "*BYE ends the program");

        s.panel.setProgramKeyboard(false);
        int forwarded = 0;
        QObject::connect(&s.panel, &DirectCommandPanel::programKeys, [&] { ++forwarded; });
        s.type(QStringLiteral("X"));
        QCoreApplication::processEvents();
        check(forwarded == 0, "keys are not forwarded once the program has ended");
    }

    {
        Session s;
        s.start();
        check(waitFor([&] { return s.output.contains(QStringLiteral("\n>")); }), "second run shows its prompt");
        s.worker.requestStop();
        check(waitFor([&] { return s.finished; }, 3000), "Stop ends a program that is waiting for keys");
    }

    std::cout << (gFailed == 0 ? "All passed\n" : "Some tests FAILED\n");
    return gFailed == 0 ? 0 : 1;
}
