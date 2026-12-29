// End-to-end check of COMAL INPUT in the IDE: the program asks, the user
// types the answer in the console terminal, and the program gets the line.
// Runs on the offscreen platform.

#include "debug_panel.h"
#include "direct_command_panel.h"
#include "language_backend.h"
#include "run_worker.h"

#include <qtermwidget.h>

#include <QApplication>
#include <QClipboard>
#include <QElapsedTimer>
#include <QTabWidget>
#include <QTest>
#include <QTreeWidget>

#include <functional>
#include <iostream>

namespace {

int gFailed = 0;

void check(bool condition, const char* what)
{
    std::cout << "  " << what << "... " << (condition ? "OK" : "FAIL") << "\n";
    if (!condition) {
        ++gFailed;
    }
}

bool waitFor(const std::function<bool()>& condition, int timeoutMs = 5000)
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

/// Console and worker, connected as in MainWindow.
struct Session {
    DirectCommandPanel panel;
    RunWorker worker;
    QString output;   // what the program printed; excludes what was typed
    QString error;
    int questions{0};
    bool finished{false};

    explicit Session(const QString& source)
    {
        QObject::connect(&worker, &RunWorker::consoleOutput, &panel, [this](const QString& text) {
            output += text;
            panel.appendOutput(text);
        }, Qt::QueuedConnection);
        QObject::connect(&worker, &RunWorker::consoleCleared, &panel, &DirectCommandPanel::clearOutputPanel,
                         Qt::QueuedConnection);
        QObject::connect(&worker, &RunWorker::lineRequested, &panel, [this](const QString& prompt) {
            ++questions;
            panel.requestLine(prompt);
        }, Qt::QueuedConnection);
        QObject::connect(&panel, &DirectCommandPanel::inputEntered, &worker, &RunWorker::provideLine);
        QObject::connect(&worker, &RunWorker::finished, &panel, [this] {
            finished = true;
            panel.endProgram();
        }, Qt::QueuedConnection);
        QObject::connect(&worker, &RunWorker::errorOccurred, &panel, [this](const QString& message) {
            finished = true;
            error = message;
            panel.endProgram();
        }, Qt::QueuedConnection);

        panel.resize(800, 400);
        panel.show();
        worker.setLanguage(LanguageId::Comal);
        worker.setSource(source);
        panel.beginLineProgram();
        worker.start();
    }

    ~Session()
    {
        worker.requestStop();
        worker.wait(5000);
    }

    QTermWidget* terminal() { return panel.findChild<QTermWidget*>(); }
    QWidget* keyboardTarget() { return terminal()->focusProxy() ? terminal()->focusProxy() : terminal(); }

    /// The visible screen, one string per line.
    QStringList screen()
    {
        QTermWidget* term = terminal();
        const int top = term->historyLinesCount();
        term->setSelectionStart(top, 0);
        term->setSelectionEnd(top + term->screenLinesCount() - 1, term->screenColumnsCount() - 1);
        return term->selectedText(true).split('\n');
    }

    bool asked(int count = 1) { return waitFor([&] { return questions >= count; }); }
    bool shows(const QString& text) { return waitFor([&] { return screen().join('\n').contains(text); }); }
    bool printed(const QString& text) { return waitFor([&] { return output.contains(text); }); }
    bool ended() { return waitFor([&] { return finished; }); }

    void type(const QString& text) { QTest::keyClicks(keyboardTarget(), text); }
    void press(Qt::Key key, int count = 1)
    {
        while (count-- > 0) {
            QTest::keyClick(keyboardTarget(), key);
        }
    }
};

/// The console on its own, at the command prompt.
struct Console {
    DirectCommandPanel panel;
    QStringList commands;

    Console()
    {
        QObject::connect(&panel, &DirectCommandPanel::lineEntered, &panel,
                         [this](const QString& line) { commands << line; });
        panel.resize(800, 400);
        panel.show();
    }

    QTermWidget* terminal() { return panel.findChild<QTermWidget*>(); }
    QWidget* keyboardTarget() { return terminal()->focusProxy() ? terminal()->focusProxy() : terminal(); }

    QStringList screen()
    {
        QTermWidget* term = terminal();
        const int top = term->historyLinesCount();
        term->setSelectionStart(top, 0);
        term->setSelectionEnd(top + term->screenLinesCount() - 1, term->screenColumnsCount() - 1);
        return term->selectedText(true).split('\n');
    }

    bool shows(const QString& text) { return waitFor([&] { return screen().join('\n').contains(text); }); }
    void type(const QString& text) { QTest::keyClicks(keyboardTarget(), text); }
    void press(Qt::Key key, int count = 1)
    {
        while (count-- > 0) {
            QTest::keyClick(keyboardTarget(), key);
        }
    }
};

} // namespace

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    std::cout << "Running COMAL terminal INPUT tests\n";

    {
        Session s(QStringLiteral("INPUT \"Name: \": name$\nPRINT \"<\";name$;\">\"\n"
                                 "INPUT \"Two numbers: \": a,b\nPRINT \"Sum\";a+b\n"));
        check(s.asked(), "INPUT asks in the terminal");
        check(!s.panel.isReadingCommand(), "there is no command prompt while a program runs");
        s.type(QStringLiteral("Grace"));
        check(s.shows(QStringLiteral("Name: Grace")), "typed text appears after the prompt");
        s.press(Qt::Key_Return);
        check(s.printed(QStringLiteral("Grace")) && s.asked(2), "the program gets the line");
        s.type(QStringLiteral("30,12"));
        s.press(Qt::Key_Return);
        check(s.printed(QStringLiteral("42")), "one line answers several variables");
        check(s.ended() && s.panel.isReadingCommand(), "the command prompt is back when the program ends");
    }

    {
        Session s(QStringLiteral("INPUT \"> \": a$\nPRINT \"[\"+a$+\"]\"\n"));
        s.asked();
        s.type(QStringLiteral("Xbcdez"));
        s.press(Qt::Key_Backspace);            // Xbcde
        s.press(Qt::Key_Home);
        s.press(Qt::Key_Delete);               // bcde
        s.type(QStringLiteral("a"));           // abcde
        s.press(Qt::Key_End);
        s.press(Qt::Key_Left);
        s.press(Qt::Key_Up);                   // does nothing
        s.type(QStringLiteral("-"));           // abcd-e
        s.press(Qt::Key_Right);
        s.type(QString::fromUtf8(" æøå"));
        check(s.shows(QString::fromUtf8("> abcd-e æøå")), "the screen follows the editing");
        s.press(Qt::Key_Return);
        check(s.printed(QString::fromUtf8("[abcd-e æøå]")), "cursor keys, Delete and Backspace edit the line");
    }

    {
        Session s(QStringLiteral("INPUT \"A: \": a$\nPRINT \"[\"+a$+\"]\"\n"));
        s.asked();
        s.press(Qt::Key_Return);
        check(s.asked(2), "an empty line is an answer (INPUT asks again)");
        s.press(Qt::Key_Return);
        check(s.printed(QStringLiteral("[]")), "a second empty line gives an empty string");
    }

    {
        // 10;20 is in the middle of the screen; the text around it must stay.
        Session s(QStringLiteral("PAGE\nCURSOR 12,1\nPRINT \"BELOW\"\nCURSOR 10,20\nINPUT \"Age: \": age\n"
                                 "PRINT \"Next\";age+1\n"));
        s.asked();
        s.type(QStringLiteral("41"));
        check(waitFor([&] { return s.screen().value(9).indexOf(QStringLiteral("Age: 41")) == 19; })
                  && s.screen().value(11).startsWith(QStringLiteral("BELOW")),
              "INPUT works at a CURSOR position");
        s.press(Qt::Key_Return);
        check(s.printed(QStringLiteral("42")) && s.shows(QStringLiteral("Next")), "the number is read");
    }

    {
        // A line that wraps at the bottom of the screen, edited near its start.
        Session s(QStringLiteral("FOR i:=1 TO 60 DO PRINT i\nINPUT \"Long: \": a$\nPRINT \"[\"+a$+\"]\"\n"));
        s.asked();
        const int columns = s.terminal()->screenColumnsCount();
        const QString text = QString(columns, QLatin1Char('m')) + QStringLiteral("END");
        s.type(text);
        s.press(Qt::Key_Home);
        s.type(QStringLiteral("S"));
        s.press(Qt::Key_End);
        s.press(Qt::Key_Backspace);
        check(waitFor([&] {   // the terminal returns a wrapped line as one
                  const QStringList lines = s.screen();
                  const QStringList answer = lines.filter(QStringLiteral("Long: "));
                  return answer.size() == 1
                      && answer[0].trimmed() == QStringLiteral("Long: S") + text.chopped(1)
                      && lines.value(lines.indexOf(answer[0]) - 1) == QStringLiteral("60");
              }), "a long line wraps and scrolls");
        s.panel.resize(600, 400);
        QTest::qWait(100);
        s.type(QStringLiteral("D"));
        s.press(Qt::Key_Return);
        check(s.printed(QStringLiteral("[S") + text + QStringLiteral("]")), "it is read in full after a resize");
    }

    {
        Session s(QStringLiteral("INPUT \"A: \": a$\nINPUT \"B: \": b$\nPRINT a$+\"/\"+b$\n"));
        s.asked();
        QApplication::clipboard()->setText(QStringLiteral("one\ntwo\n"));
        QTest::keyClick(s.keyboardTarget(), Qt::Key_V, Qt::ControlModifier);
        check(s.printed(QStringLiteral("one/two")), "pasted lines answer one INPUT each");
        check(s.shows(QStringLiteral("B: two")), "and appear at their prompts");
    }

    {
        Session s(QStringLiteral("INPUT \"A: \": a$\nPRINT \"[\"+a$+\"]\"\n"));
        s.asked();
        s.type(QStringLiteral("abc"));
        s.shows(QStringLiteral("A: abc"));
        s.panel.clearOutputPanel();
        check(waitFor([&] { return s.screen().value(0).startsWith(QStringLiteral("A: abc")); }),
              "Clear keeps the question and the answer so far");
        s.panel.appendOutput(QStringLiteral("\nother\n"));
        s.type(QStringLiteral("d"));
        check(waitFor([&] { return s.screen().value(2).startsWith(QStringLiteral("abcd")); }),
              "other output does not mix with the answer");
        s.press(Qt::Key_Return);
        check(s.printed(QStringLiteral("[abcd]")), "the answer is complete");
    }

    {
        Session s(QStringLiteral("INPUT \"A: \": a$\nPRINT \"AFTER\"\n"));
        s.asked();
        s.type(QStringLiteral("abc"));
        s.worker.requestStop();
        check(s.ended() && s.error.isEmpty(), "Stop ends a waiting INPUT");
        check(!s.output.contains(QStringLiteral("AFTER")) && s.questions == 1, "nothing runs after Stop");
        s.panel.appendOutput(QStringLiteral("READY"));
        check(waitFor([&] { return s.screen().filter(QStringLiteral("READY")).value(0).startsWith(QStringLiteral("READY")); }),
              "later output starts on a new line");
    }

    {
        Session s(QStringLiteral("INPUT \"A: \": a$\nPRINT \"[\"+a$+\"]\"\n"));
        s.asked();
        s.worker.requestBreak();
        QTest::qWait(100);
        check(s.questions == 1, "Break does not answer INPUT");
        s.type(QStringLiteral("abc"));
        s.press(Qt::Key_Return);
        QTest::qWait(200);
        check(!s.finished && !s.output.contains(QStringLiteral("[")), "the program pauses after the answer");
        s.worker.requestContinue();
        check(s.printed(QStringLiteral("[abc]")) && s.ended(), "Continue goes on with the answer");
    }

    {
        // PAGE clears what was printed before it, never what comes after.
        Session s(QStringLiteral("FOR i:=1 TO 100 DO PRINT i\nPRINT \"OLD\"\nPAGE\nPRINT \"NEW\"\n"));
        check(s.ended() && waitFor([&] { return s.screen().value(0).startsWith(QStringLiteral("NEW")); })
                  && !s.screen().join('\n').contains(QStringLiteral("OLD")),
              "PAGE comes after the output before it");
        check(s.terminal()->historyLinesCount() == 0, "and empties the scrollback");
    }

    {
        // Output is batched: an endless PRINT loop leaves the GUI responsive.
        Session s(QStringLiteral("LOOP\nPRINT \"x\";\nENDLOOP\n"));
        check(waitFor([&] { return s.output.size() > 20000; }), "an endless PRINT loop keeps printing");
        QElapsedTimer timer;
        timer.start();
        QTest::qWait(50);
        check(timer.elapsed() < 1000, "and the GUI keeps up");
        s.worker.requestStop();
        check(s.ended(), "Stop ends it");
    }

    {
        // Direct commands are typed at a prompt in the same terminal.
        Console c;
        check(c.shows(QStringLiteral("> ")) && c.panel.isReadingCommand(), "the terminal shows a command prompt");
        c.type(QStringLiteral("PRINT 1"));
        c.press(Qt::Key_Return);
        check(waitFor([&] { return c.commands == QStringList{QStringLiteral("PRINT 1")}; }),
              "a line typed at the prompt is a direct command");
        check(!c.panel.isReadingCommand(), "the prompt waits for the command to finish");
        c.panel.endProgram();   // as when the command has run
        c.type(QStringLiteral("PRINT 2"));
        c.press(Qt::Key_Return);
        waitFor([&] { return c.commands.size() == 2; });
        c.panel.endProgram();
        c.press(Qt::Key_Return);
        QTest::qWait(200);
        check(c.panel.isReadingCommand() && c.commands.size() == 2, "an empty line is not a command");
        c.press(Qt::Key_Up, 2);
        check(c.shows(QStringLiteral("> PRINT 1")), "Up recalls earlier commands");
        c.press(Qt::Key_Return);
        check(waitFor([&] { return c.commands.value(2) == QStringLiteral("PRINT 1"); }), "a recalled command runs");
        c.panel.endProgram();
        c.type(QStringLiteral("ab"));
        c.press(Qt::Key_Up);
        c.press(Qt::Key_Down);
        c.type(QStringLiteral("c"));
        check(c.shows(QStringLiteral("> abc")), "Down returns to the line being typed");
        c.panel.appendOutput(QStringLiteral("BANNER\n"));
        check(waitFor([&] {
                  const QStringList lines = c.screen();
                  const int banner = lines.indexOf(QStringLiteral("BANNER"));
                  return banner > 0 && lines.value(banner + 1).startsWith(QStringLiteral("> abc"))
                      && lines.filter(QStringLiteral("> abc")).size() == 1;
              }), "output at the prompt goes above it");
        c.type(QStringLiteral("d"));
        c.press(Qt::Key_Return);
        check(waitFor([&] { return c.commands.value(3) == QStringLiteral("abcd"); }), "and the command is kept");
        c.panel.beginLineProgram();
        c.panel.appendOutput(QStringLiteral("OUT\n"));
        c.panel.endProgram();
        check(c.shows(QStringLiteral("OUT\n> ")), "the prompt follows the program's output");
    }

    {
        // A COMAL program paused at a breakpoint reports its variables and call stack.
        RunWorker worker;
        DebugState state;
        QObject::connect(&worker, &RunWorker::debugStateChanged, &worker,
                         [&](const DebugState& s) { state = s; }, Qt::QueuedConnection);
        worker.setLanguage(LanguageId::Comal);
        worker.setSource(QStringLiteral("count:=41\nname$:=\"Ada\"\nPRINT count\n"));
        worker.setBreakpoints({3});
        worker.start();
        check(waitFor([&] { return !state.isEmpty(); }) && state.size() == 2, "a pause reports two COMAL tables");
        QString variables;
        for (const QStringList& row : state.value(0).rows)
            variables += row.join(QChar('|')) + QChar('/');
        check(state.value(0).title == QStringLiteral("Variables") && variables.contains(QStringLiteral("count"))
                  && variables.contains(QStringLiteral("41")) && variables.contains(QStringLiteral("Ada")),
              "the Variables table has the values");
        worker.requestContinue();
        check(waitFor([&] { return worker.isFinished(); }), "the program goes on after Continue");

        // The debug panel shows a backend's tables, Breakpoints last.
        DebugPanel panel;
        auto* tabs = panel.findChild<QTabWidget*>();
        const auto titles = [&] {
            QStringList list;
            for (int i = 0; i < tabs->count(); ++i)
                list << tabs->tabText(i);
            return list;
        };
        panel.showTables(BackendFactory::debugLayout(LanguageId::Comal));
        check(titles() == QStringList{QStringLiteral("Variables"), QStringLiteral("Call Stack"), QStringLiteral("Breakpoints")},
              "COMAL tabs");
        panel.updateTables(state);
        auto* tree = qobject_cast<QTreeWidget*>(tabs->widget(0));
        check(tree && tree->topLevelItemCount() == state[0].rows.size(), "the tables are filled at a pause");
        panel.showTables(BackendFactory::debugLayout(LanguageId::Z80Assembly));
        check(titles() == QStringList{QStringLiteral("Registers"), QStringLiteral("Flags"), QStringLiteral("Memory"),
                                      QStringLiteral("Disassembly"), QStringLiteral("Breakpoints")},
              "Z80 tabs replace them");
        int activated = 0;
        QObject::connect(&panel, &DebugPanel::lineActivated, &panel, [&](int line) { activated = line; });
        DebugState z80 = BackendFactory::debugLayout(LanguageId::Z80Assembly);
        z80[3].rows = {{"0100h", "06 04", "LD B,4", "line 4"}};
        z80[3].sourceLines = {4};
        z80[3].currentRow = 0;
        panel.updateTables(z80);
        auto* disassembly = qobject_cast<QTreeWidget*>(tabs->widget(3));
        QTreeWidgetItem* row = disassembly->topLevelItem(0);
        emit disassembly->itemActivated(row, 0);
        check(row->font(0).bold() && activated == 4, "the current row is bold and activating it shows its line");
    }

    std::cout << (gFailed == 0 ? "All passed\n" : "Some tests FAILED\n");
    return gFailed == 0 ? 0 : 1;
}
