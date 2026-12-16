#pragma once

#include <QByteArray>
#include <QSize>
#include <QWidget>

class QTermWidget;
class QLineEdit;
class QLabel;
class QSocketNotifier;

// Combined output log + command input (REPL).
// Upper area: terminal (PRINT, errors, Z80 console).
// Lower area: single-line input for direct COMAL commands and COMAL INPUT.
// While a Z80 program runs, the terminal itself is the keyboard: keys go
// straight to the program (programKeys) and the input line is hidden.
class DirectCommandPanel : public QWidget {
    Q_OBJECT

public:
    explicit DirectCommandPanel(QWidget *parent = nullptr);

    void appendOutput(const QString &text);
    void clearOutputPanel();
    void focusInput();
    void setInputEnabled(bool enabled);
    bool isInputForProgram() const;

    /// Show the input block marker in the output and set prompt in input line.
    void showInputMarker(const QString &prompt);

    /// Echo user input into the output area (replacing the block marker).
    void echoInput(const QString &text);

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
    void lineEntered(const QString &line);

    /// Keys typed in the terminal while setProgramKeyboard(true), as the
    /// terminal encodes them (Return = CR, Backspace = BS, arrows = ESC sequences).
    void programKeys(const QByteArray &keys);

protected:
    /// Lets Ctrl+letter reach a running program instead of the menu shortcuts.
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
    bool inputForProgram_{false};
    bool programKeyboard_{false};
};
