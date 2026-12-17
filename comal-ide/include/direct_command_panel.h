#pragma once

#include "terminal_line_editor.h"

#include <QByteArray>
#include <QSize>
#include <QWidget>

class QTermWidget;
class QLineEdit;
class QLabel;
class QSocketNotifier;

// Console of running programs + box for direct commands.
// Upper area: terminal (PRINT, INPUT, errors, Z80 console).
// Lower area: single-line box for direct COMAL commands, used when idle.
// COMAL INPUT reads a line typed in the terminal (requestLine/inputEntered).
// A Z80 program gets the terminal's keys directly (programKeys) and the box
// is hidden.
class DirectCommandPanel : public QWidget {
    Q_OBJECT

public:
    explicit DirectCommandPanel(QWidget *parent = nullptr);

    void appendOutput(const QString &text);
    void clearOutputPanel();
    void focusInput();

    /// A COMAL program runs: the command box is disabled, and keys typed in
    /// the terminal are kept for its next INPUT.
    void beginComalProgram();
    /// It ended or is being stopped: drop an unfinished INPUT.
    void endComalProgram();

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

    /// Route terminal keystrokes to a running program (true) or ignore
    /// them and show the COMAL input line (false). While routed, the terminal
    /// is a CP/M console: at least 80x24, and LF does not imply CR.
    void setProgramKeyboard(bool enabled);
    bool isProgramKeyboard() const { return programKeyboard_; }

    /// Give keyboard focus to the terminal.
    void focusTerminal();

signals:
    /// A direct command from the command box.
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
    void onCommandEntered();
    void showOutputContextMenu(const QPoint &pos);
    void clearOutput();
    void saveOutput();

private:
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
    QLineEdit *input_;
    QLabel    *promptLabel_;
    QWidget   *inputRow_;
    TerminalLineEditor lineEditor_;
    QString inputPrompt_;
    bool comalProgram_{false};
    bool programKeyboard_{false};
};
