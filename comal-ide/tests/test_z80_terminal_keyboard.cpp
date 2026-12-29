// End-to-end check of the Z80 console in the IDE: keys typed into the
// console terminal widget reach a running CP/M program (BBC BASIC) through
// DirectCommandPanel::programKeys -> RunWorker (IConsoleInput) -> BDOS,
// and the program's output comes back. Runs on the offscreen platform.

#include "direct_command_panel.h"
#include "run_worker.h"

#include <qtermwidget.h>

#include <QAction>
#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QImage>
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
                worker.provideKeys(keys);
            }
        });
        QObject::connect(&worker, &RunWorker::consoleOutput, &panel, [this](const QString& text) {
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

    void start(const QString& program = QStringLiteral(OPENCOMAL_SOURCE_DIR "/tests/cpm/bbcbasic/BBCBASIC.COM"),
               const QString& sourceText = QString())
    {
        worker.setLanguage(LanguageId::Z80Assembly);
        worker.setProgramPath(program);
        worker.setCpmDrivePath(driveDir.path());
        worker.setSource(sourceText);
        panel.setProgramKeyboard(true);
        worker.start();
    }

    QTermWidget* terminal() { return panel.findChild<QTermWidget*>(); }

    /// The visible screen, one string per line.
    QStringList screen()
    {
        QTermWidget* term = terminal();
        const int top = term->historyLinesCount();
        term->setSelectionStart(top, 0);
        term->setSelectionEnd(top + term->screenLinesCount() - 1, term->screenColumnsCount() - 1);
        return term->selectedText(true).split('\n');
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

        // More than the pty buffer holds: must neither hang nor lose text.
        s.type(QStringLiteral("FOR I%=1 TO 1000:PRINT \"ABCDEFGHIJKLMNOPQRST\":NEXT:PRINT 7*11"));
        s.press(Qt::Key_Return);
        check(waitFor([&] { return s.screen().join(QChar()).contains(QStringLiteral("        77")); }),
              "a flood of output reaches the screen");
        check(s.output.count(QStringLiteral("ABCDEFGHIJKLMNOPQRST\r")) == 1000, "no output is lost");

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
        // GSX graphics (BDOS 115): GSXTEST draws its background and the
        // worker hands the picture on. It runs as under CP/M 2.2, polling the
        // keyboard between keys as on a real machine.
        Session s;
        QImage frame;
        QObject::connect(&s.worker, &RunWorker::graphicsFrame, &s.panel,
                         [&](const QImage& f) { frame = f; }, Qt::QueuedConnection);
        s.start(QStringLiteral(OPENCOMAL_SOURCE_DIR "/tests/cpm/gsx/GSXTEST.COM"));
        check(waitFor([&] { return s.output.contains(QStringLiteral("Test background")); }), "GSXTEST shows its menu");
        s.type(QStringLiteral("X"));
        check(waitFor([&] { return !frame.isNull() && (frame.pixel(160, 100) & 0xFFFFFF) == 0x00FF00
                                    && (frame.pixel(480, 300) & 0xFFFFFF) == 0xFF0000; }),
              "the GSX picture reaches the IDE");
        s.type(QStringLiteral(" "));
        s.press(Qt::Key_Escape);
        check(waitFor([&] { return s.finished; }), "Escape leaves GSXTEST");
    }

    {
        Session s;
        s.start();
        check(waitFor([&] { return s.output.contains(QStringLiteral("\n>")); }), "second run shows its prompt");
        s.worker.requestStop();
        check(waitFor([&] { return s.finished; }, 3000), "Stop ends a program that is waiting for keys");
    }

    {
        Session s;
        s.start();
        check(waitFor([&] { return s.output.contains(QStringLiteral("\n>")); }), "third run shows its prompt");
        s.type(QStringLiteral("REPEAT:PRINT \"X\";:UNTIL FALSE"));
        s.press(Qt::Key_Return);
        check(waitFor([&] { return s.output.size() > 20000; }), "endless printing keeps the GUI running");
        s.worker.requestStop();
        check(waitFor([&] { return s.finished; }, 3000), "Stop ends a program that prints without pause");
    }

    {
        // Full-screen output in the style of Turbo Pascal's editor: VT100
        // codes sent through BIOS CONOUT, a bare LF, and BIOS CONIN.
        Session s;
        const QString source = QStringLiteral(R"(
    ORG $0100
    ld hl,text : call print
    ld a,9 : call bios : ld c,a : ld a,12 : call bios   ; CONIN, CONOUT
    ld hl,last : call print
    ld a,9 : call bios
    jp 0
print:  ld a,(hl) : or a : ret z
    push hl : ld c,a : ld a,12 : call bios : pop hl
    inc hl : jr print
bios:   ld hl,(1) : ld l,a : jp (hl)
text:   db 27,"[2J",27,"[H","TOPLEFT",27,"[5;10H","AB",10,"C",27,"[24;74H","CORNER",27,"[10;1H",0
last:   db 27,"[1;1H",27,"[K",27,"[7m","DONE",0
)");
        const QString path = s.driveDir.filePath(QStringLiteral("SCREEN.ASM"));
        QFile file(path);
        check(file.open(QIODevice::WriteOnly), "create full-screen program");
        file.close();
        s.panel.resize(300, 120);   // smaller than 80x24: the panel must make room
        s.start(path, source);

        check(waitFor([&] { return s.screen().value(0).startsWith(QStringLiteral("TOPLEFT"))
                                && s.screen().value(23).contains(QStringLiteral("CORNER")); }),
              "cursor addressing reaches both corners of an 80x24 screen");
        check(s.terminal()->screenColumnsCount() >= 80 && s.terminal()->screenLinesCount() >= 24,
              "terminal is at least 80x24 while a program runs");
        check(s.screen().value(23).indexOf(QStringLiteral("CORNER")) == 73, "CORNER is at column 74");
        check(s.screen().value(4).indexOf(QStringLiteral("AB")) == 9
                  && s.screen().value(5).indexOf(QStringLiteral("C")) == 11,
              "a bare LF moves straight down");
        s.type(QStringLiteral("k"));
        check(waitFor([&] { return s.screen().value(0).trimmed() == QStringLiteral("DONE"); }),
              "erase to end of line clears the old text");
        check(s.screen().value(9).startsWith(QStringLiteral("k")), "BIOS CONIN returns the typed key");
        s.type(QStringLiteral("k"));
        check(waitFor([&] { return s.finished; }), "warm boot ends the full-screen program");
        s.panel.setProgramKeyboard(false);
        s.panel.appendOutput(QStringLiteral("\nONE\nTWO\n"));
        check(waitFor([&] { return s.screen().contains(QStringLiteral("TWO")); }),
              "COMAL output gets CR LF again afterwards");
    }

    {
        // Menu shortcuts must not take WordStar-style control keys from a program.
        DirectCommandPanel panel;
        int triggered = 0;
        QAction save;
        save.setShortcut(QKeySequence(Qt::CTRL | Qt::Key_S));
        panel.addAction(&save);
        QObject::connect(&save, &QAction::triggered, [&] { ++triggered; });
        QByteArray keys;
        QObject::connect(&panel, &DirectCommandPanel::programKeys, [&](const QByteArray& k) { keys += k; });
        panel.show();
        panel.activateWindow();
        check(QTest::qWaitForWindowActive(&panel), "shortcut test window is active");
        auto* terminal = panel.findChild<QTermWidget*>();
        QWidget* target = terminal->focusProxy() ? terminal->focusProxy() : terminal;

        panel.setProgramKeyboard(true);
        QTest::keyClick(target, Qt::Key_S, Qt::ControlModifier);
        check(keys == "\x13" && triggered == 0, "Ctrl+S goes to the running program");
        panel.setProgramKeyboard(false);
        QTest::keyClick(target, Qt::Key_S, Qt::ControlModifier);
        check(keys == "\x13" && triggered == 1, "Ctrl+S is the menu shortcut otherwise");
    }

    {
        // Bold text must stay on the character grid, or the cursor drifts
        // away from it. Noto Sans Mono 12 is a font where it did. Compare the
        // last column with a '#' painted on its own, in bold after 70 others.
        DirectCommandPanel panel;
        panel.resize(1400, 500);
        panel.show();
        panel.setProgramKeyboard(true);
        auto* terminal = panel.findChild<QTermWidget*>();
        QWidget* display = terminal->focusProxy() ? terminal->focusProxy() : terminal;
        bool aligned = true;
        for (const char* family : {"Noto Sans Mono", "Monospace", "DejaVu Sans Mono", "Liberation Mono"}) {
            // A family that is not installed is replaced by whatever the system picks,
            // which may not be monospaced at all.
            if (!QFontDatabase::hasFamily(QLatin1String(family))) {
                std::cout << "    " << family << ": not installed, skipped\n";
                continue;
            }
            for (int size = 8; size <= 18; ++size) {
                panel.applyFont(QFont(QLatin1String(family), size));
                panel.appendOutput(QStringLiteral("\x1b[0m\x1b[2J\x1b[?25l\x1b[1;1H\x1b[1m%1#\x1b[3;71H#").arg(QString(70, 'M')));
                QTest::qWait(60);
                const QImage image = display->grab().toImage();
                const auto rightEdge = [&](int fromY, int toY) {
                    const QRgb background = image.pixel(image.width() / 2, image.height() - 8);
                    const int limit = image.width() - 40;   // leave out the scroll bar
                    for (int x = limit; x > 0; --x) {
                        for (int y = fromY; y < toY; ++y) {
                            if (image.pixel(x, y) != background) {
                                return x;
                            }
                        }
                    }
                    return 0;
                };
                const int line = QFontMetrics(terminal->getTerminalFont()).height();
                const int inRun = rightEdge(4, 4 + line);
                const int alone = rightEdge(4 + 2 * line - 2, 4 + 3 * line + 2);
                if (alone == 0 || std::abs(inRun - alone) > 1) {
                    std::cout << "    " << family << " " << size << ": " << inRun << " vs " << alone << "\n";
                    aligned = false;
                }
            }
        }
        check(aligned, "bold text stays on the character grid");
    }

    {
        // Breakpoints and Continue in a Z80 program, as the IDE drives them.
        QTemporaryDir dir;
        const QString asmPath = dir.filePath(QStringLiteral("loop.asm"));
        QFile::copy(QStringLiteral(OPENCOMAL_SOURCE_DIR "/tests/assembly/hello_loop.asm"), asmPath);
        QFile file(asmPath);
        check(file.open(QIODevice::ReadOnly), "read the loop program");
        const QString source = QString::fromUtf8(file.readAll());

        RunWorker worker;
        QList<int> pauses;
        int registerUpdates = 0;
        QString output;
        bool finished = false;
        QObject::connect(&worker, &RunWorker::suspended, &worker, [&](int line) { pauses << line; }, Qt::QueuedConnection);
        QObject::connect(&worker, &RunWorker::debugStateChanged, &worker, [&](const DebugState& state) {
            if (!state.isEmpty() && state[0].title == QStringLiteral("Registers") && !state[0].rows.isEmpty()
                && state.size() == 4 && state[3].currentRow >= 0)
                ++registerUpdates;
        }, Qt::QueuedConnection);
        QObject::connect(&worker, &RunWorker::consoleOutput, &worker, [&](const QString& text) { output += text; },
                         Qt::QueuedConnection);
        QObject::connect(&worker, &RunWorker::finished, &worker, [&] { finished = true; }, Qt::QueuedConnection);
        worker.setLanguage(LanguageId::Z80Assembly);
        worker.setProgramPath(asmPath);
        worker.setCpmDrivePath(dir.path());
        worker.setSource(source);
        worker.setBreakpoints({7});   // ld c,9 in the loop
        worker.start();
        check(waitFor([&] { return pauses.size() == 1; }) && pauses[0] == 7 && worker.isSuspended(),
              "a breakpoint pauses the Z80 program at its line");
        check(waitFor([&] { return registerUpdates == 1; }), "the pause reports registers and the current instruction");
        worker.requestContinue();
        check(waitFor([&] { return pauses.size() == 2; }) && waitFor([&] { return output.count(QStringLiteral("Hello")) == 1; }),
              "Continue runs once round the loop to the breakpoint");
        worker.setBreakpoints({});
        worker.requestContinue();
        check(waitFor([&] { return finished; }) && output.count(QStringLiteral("Hello")) == 4,
              "without breakpoints it runs to the end");
        worker.wait(5000);
    }

    std::cout << (gFailed == 0 ? "All passed\n" : "Some tests FAILED\n");
    return gFailed == 0 ? 0 : 1;
}
