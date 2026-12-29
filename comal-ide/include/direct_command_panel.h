#pragma once

#include "terminal_line_editor.h"

#include <QByteArray>
#include <QSize>
#include <QWidget>

#include <vector>

class QTermWidget;
class QSocketNotifier;

// The console: one terminal for direct commands, program output (PRINT,
// errors, the Z80 console) and program input.
// When nothing runs, the terminal shows a prompt and reads a direct COMAL
// command (lineEntered), with Up/Down history.
// COMAL INPUT reads a line typed in the terminal (requestLine/inputEntered).
// A Z80 program gets the terminal's keys directly (programKeys).
class DirectCommandPanel : public QWidget {
    Q_OBJECT

public:
    explicit DirectCommandPanel(QWidget *parent = nullptr);

    void appendOutput(const QString &text);
    void clearOutputPanel();

    /// A program that reads lines runs (COMAL): the command prompt goes away,
    /// and keys typed in the terminal are kept for its next INPUT. A program
    /// that reads keys uses setProgramKeyboard(true) instead.
    void beginLineProgram();
    /// A program ended: drop an unfinished INPUT and show the command prompt.
    void endProgram();
    /// It is being stopped: drop an unfinished INPUT. The prompt comes back
    /// with endProgram().
    void cancelInput();

    /// Show the command prompt, unless a program runs or it is already shown.
    void showPrompt();
    bool isReadingCommand() const { return readingCommand_; }

    /// COMAL INPUT: let the user type a line in the terminal, at the cursor.
    /// The answer arrives as inputEntered(). @p prompt is the text already
    /// shown before it; it is only needed to show it again after Clear.
    void requestLine(const QString &prompt);
    bool isReadingLine() const { return lineEditor_.isActive(); }

    /// Apply font to output panel
    void applyFont(const QFont &font);

    /// Colour scheme used unless the user picks another one in Settings.
    static QString defaultColorScheme();

    /// Apply a qtermwidget colour scheme; an unknown name selects the default.
    void applyColorScheme(const QString &name);

    /// Route terminal keystrokes to a running program (true) or back to the
    /// line editor (false). While routed, the terminal is a CP/M console: at
    /// least 80x24, and LF does not imply CR.
    void setProgramKeyboard(bool enabled);
    bool isProgramKeyboard() const { return programKeyboard_; }

    /// Give keyboard focus to the terminal.
    void focusTerminal();

signals:
    /// A direct command typed at the prompt; never empty. The prompt comes
    /// back with endProgram() or showPrompt().
    void lineEntered(const QString &line);

    /// The answer to requestLine(); may be empty.
    void inputEntered(const QString &line);

    /// Keys typed in the terminal while setProgramKeyboard(true), as the
    /// terminal encodes them (Return = CR, Backspace = BS, arrows = ESC sequences).
    void programKeys(const QByteArray &keys);

protected:
    /// Keeps keys meant for a running program from the menu shortcuts, and
    /// follows changes of the terminal's size.
    bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
    void showOutputContextMenu(const QPoint &pos);
    void clearOutput();
    void saveOutput();

private:
    void lineFinished(const QString &line);
    void updateTerminalMinimumSize();
    void setTerminalFont(const QFont &font);
    QWidget *terminalDisplay() const;   // the child that paints and takes keys

    /// Queue text for the terminal. The terminal reads its pty on this same
    /// thread, so a blocking write of more than the pty holds would deadlock.
    void writeTerminal(const QString &text);
    void flushTerminal();

    QTermWidget *output_;
    QSocketNotifier *terminalWritable_{nullptr};
    QByteArray pendingOutput_;
    QSize cellSize_;
    TerminalLineEditor lineEditor_;
    QString inputPrompt_;
    std::vector<QString> history_;   // direct commands, oldest first
    bool readingCommand_{false};
    bool atLineStart_{true};         // the last text written ended a line
    bool comalProgram_{false};
    bool programKeyboard_{false};
};
