#pragma once

#include <QThread>
#include <QString>
#include <QVariantList>
#include <memory>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include "language_profile.h"
#include "language_backend.h"

class QTimer;
namespace comal::runtime { class Interpreter; }
namespace comal::graphics { class Scene; }
class QtIO;

class ComalBackend;

/// Worker thread that executes source through the selected language backend.
/// The backend controls the run (Stop, Break, breakpoints); the worker turns
/// what it reports into signals for the GUI.
class RunWorker : public QThread, private IBackendHost {
    Q_OBJECT

public:
    explicit RunWorker(QObject *parent = nullptr);
    ~RunWorker() override;

    /// Set an external (persistent) interpreter to use instead of creating a new one.
    /// If set before start(), this interpreter will be reused across multiple runs.
    /// @p io is the I/O backend that @p interp already uses.
    void setExternalInterpreter(std::shared_ptr<comal::runtime::Interpreter> interp, QtIO *io);

    /// Set the source code to execute (call before start()).
    void setSource(const QString &source);

    /// Set a single direct command to execute (call before start()).
    void setDirectCommand(const QString &command);

    /// Set the source language; this picks the backend.
    void setLanguage(LanguageId language);

    /// Set the current program path (used by non-COMAL backends).
    void setProgramPath(const QString &programPath);

    /// Set the host folder mapped as the CP/M drive for Z80 file I/O.
    void setCpmDrivePath(const QString &cpmDrivePath);

    /// Run the CP/M command prompt instead of a program.
    void setCpmPrompt(bool enabled) { cpmPrompt_ = enabled; }
    void setCpm3(bool enabled) { cpm3_ = enabled; }

    /// Use an external (persistent) graphics scene.
    void setGraphicsScene(comal::graphics::Scene* scene);

    /// The I/O of the COMAL interpreter that runs (for signal/slot wiring);
    /// nullptr for other languages.
    QtIO *io() const;

    /// Access the interpreter's graphics scene (for rendering after signals).
    const comal::graphics::Scene& graphicsScene() const;

    /// Queue keys typed in the console terminal for a running Z80 program (thread-safe).
    void provideZ80Keys(const QByteArray &keys);

    /// Request the interpreter to stop (thread-safe).
    void requestStop();

    /// Request the interpreter to break (pause execution).
    void requestBreak();

    /// Request the interpreter to continue after a break.
    void requestContinue();

    /// Return true if the interpreter is currently suspended.
    bool isSuspended() const;

    /// Enable or disable single-step mode.
    void setSingleStep(bool enable);

    /// Set line-number breakpoints for the next run.
    void setBreakpoints(const std::vector<int> &lines);

    /// Queue a coalesced scene-changed signal (thread-safe).
    void queueSceneChanged();

    /// Called by the GUI thread after rendering a sceneChanged notification.
    void onSceneRendered();

signals:
    /// Emitted when execution finishes normally.
    void finished();

    /// Emitted when execution ends with an error.
    void errorOccurred(const QString &message, int lineNumber);

    /// Emitted when the graphics scene has changed (DRAW executed).
    void sceneChanged();

    /// Emitted when execution is suspended (break/step).
    void suspended(int lineNumber);

    /// Emitted when execution is suspended, with current variables.
    void variablesChanged(const QVariantList &variables);

    /// Emitted when execution is suspended, with current call stack.
    void callStackChanged(const QVariantList &frames);

    /// Emitted when Z80 execution is suspended, with current register values.
    void z80RegistersChanged(const QVariantList &registers);

    /// Emitted when Z80 execution is suspended, with current flag values.
    void z80FlagsChanged(const QVariantList &flags);

    /// Emitted when Z80 execution is suspended, with a memory window.
    void z80MemoryChanged(const QVariantList &memoryRows);

    /// Emitted when Z80 execution is suspended, with disassembly around the PC.
    void z80DisassemblyChanged(const QVariantList &lines);

    // ── Assembly workflow signals (Z80Assembly only) ──
    
    /// Emitted when assembly phase begins for Z80 source.
    /// Parameter: source file path
    void assemblyStarted(const QString &sourcePath);

    /// Emitted when assembly phase completes successfully.
    /// Parameters: output (.COM) file path, listing file path, elapsed seconds, console output
    void assemblySucceeded(const QString &outputPath, const QString &listingPath, double elapsedSeconds, const QString &consoleOutput);

    /// Emitted when assembly phase fails.
    /// Parameters: error message, error line number (0 if unknown), console output
    void assemblyFailed(const QString &errorMessage, int errorLine, const QString &consoleOutput);

    /// Emitted when Z80 program produces runtime output (BDOS function 9, etc.)
    void z80RuntimeOutput(const QString &output);

    /// Emitted when a running Z80 program blocks waiting for a key and none is queued.
    void z80InputRequested();

protected:
    void run() override;

private:
    // IBackendHost, called on the worker thread.
    void backendSuspended(int sourceLine) override;
    void backendComalState(const QVariantList &variables, const QVariantList &frames) override;
    void backendZ80State(const Z80DebugSnapshot &snapshot) override;
    void backendOutput(const QString &text) override;
    void backendKeyWanted() override;
    void backendSceneChanged() override;

    ComalBackend *comalBackend() const;
    void prepareRun();

    // Z80 console output is batched: a full-screen program sends thousands of
    // single characters, and one GUI event for each would starve the GUI.
    void queueZ80Output(const QString &text);   // worker thread; waits when the buffer is full
    void flushZ80Output();                      // any thread

    std::unique_ptr<ILanguageBackend> backend_;
    LanguageId language_{LanguageId::Comal};
    std::shared_ptr<comal::runtime::Interpreter> externalInterp_;   // kept for a new COMAL backend
    QtIO *externalIo_{nullptr};
    comal::graphics::Scene *scene_{nullptr};
    QString  source_;
    QString  directCmd_;
    QString  programPath_;
    QString  cpmDrivePath_;
    bool     cpmPrompt_{false};
    bool     cpm3_{false};
    std::atomic<bool> sceneSignalPending_{false};
    std::atomic<bool> sceneSignalDirty_{false};
    std::atomic<bool> stopping_{false};
    QTimer *z80OutputTimer_;             // GUI thread, active while a Z80 program runs
    std::mutex z80OutputMutex_;
    std::condition_variable z80OutputCv_;
    QString z80Output_;                  // guarded by z80OutputMutex_
};
