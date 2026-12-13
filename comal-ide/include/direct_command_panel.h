#pragma once

#include <QWidget>

class QTermWidget;
class QLineEdit;
class QLabel;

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

    /// Route terminal keystrokes to a running program (true) or ignore
    /// them and show the COMAL input line (false).
    void setProgramKeyboard(bool enabled);
    bool isProgramKeyboard() const { return programKeyboard_; }

    /// Give keyboard focus to the terminal.
    void focusTerminal();

signals:
    void lineEntered(const QString &line);

    /// Keys typed in the terminal while setProgramKeyboard(true), as the
    /// terminal encodes them (Return = CR, Backspace = DEL, arrows = ESC sequences).
    void programKeys(const QByteArray &keys);

private slots:
    void onCommandEntered();
    void showOutputContextMenu(const QPoint &pos);
    void clearOutput();
    void saveOutput();

private:
    QTermWidget *output_;
    QLineEdit *input_;
    QLabel    *promptLabel_;
    QWidget   *inputRow_;
    bool inputForProgram_{false};
    bool programKeyboard_{false};
};
