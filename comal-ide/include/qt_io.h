#pragma once

#include "comal_io.h"

#include <QObject>
#include <QString>
#include <QMutex>
#include <QWaitCondition>
#include <string>

/// Qt-signal-based I/O backend for the GUI.
///
/// The interpreter runs on a worker thread.  This class emits signals
/// (queued connection → GUI thread) for output and blocks the worker
/// thread on a QWaitCondition when input is needed.
///
/// The GUI connects to the signals and calls provideInput() when the
/// user has typed a line in the console terminal.
class QtIO : public QObject, public comal::runtime::IOInterface {
    Q_OBJECT

public:
    explicit QtIO(QObject *parent = nullptr);

    // -- IOInterface (called on the worker thread) --------------------
    void print(const std::string& text) override;
    /// Throws EscapeSignal when cancelInput() ends the wait.
    std::string readLine() override;
    void clearScreen() override;
    void setCursor(int row, int col) override;

    // -- Called from the GUI thread -----------------------------------
    /// Supply the input line that readLine() is waiting for. Ignored when
    /// it is not waiting, so a late answer cannot reach a later INPUT.
    void provideInput(const QString &line);

    /// The program is being stopped: end the current readLine() and any
    /// later one, until resetInput().
    void cancelInput();
    void resetInput();

signals:
    /// Emitted when the runtime calls print().
    void textOutput(const QString &text);

    /// Emitted when the runtime calls clearScreen() (PAGE).
    void screenCleared();

    /// Emitted when the runtime calls setCursor() (CURSOR).
    void cursorMoved(int row, int col);

    /// Emitted when the runtime needs a line of input.
    /// @p prompt is the text printed since the last newline (the INPUT prompt).
    void inputRequested(const QString &prompt);

private:
    QMutex          readerMutex_;     // one readLine() at a time (SPAWN)
    QMutex          inputMutex_;      // guards the members below
    QWaitCondition  inputReady_;
    QString         inputLine_;
    bool            waiting_{false};
    bool            inputAvailable_{false};
    bool            cancelled_{false};
    QString         pendingPrompt_;   // text since last newline
};
