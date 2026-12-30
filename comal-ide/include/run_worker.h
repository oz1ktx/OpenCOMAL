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

class ComalBackend;
class QtIO;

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
    /// Assemble the source without running it (Program > Assemble).
    void setAssembleOnly(bool enabled) { assembleOnly_ = enabled; }

    /// Use an external (persistent) graphics scene.
    void setGraphicsScene(comal::graphics::Scene* scene);

    LanguageId language() const { return language_; }
    /// How the program reads the console: lines or keys.
    ConsoleMode consoleMode() const;

    /// Access the interpreter's graphics scene (for rendering after signals).
    const comal::graphics::Scene& graphicsScene() const;

    /// Keys typed in the console terminal, for a program that reads keys (thread-safe).
    void provideKeys(const QByteArray &keys);
    /// The mouse over the Graphics panel's picture (see ILanguageBackend::providePointer).
    void providePointer(bool over, const QPoint &position, int button);
    /// The line asked for with lineRequested() (thread-safe).
    void provideLine(const QString &line);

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
    /// The program's GSX picture changed (CP/M programs).
    void graphicsFrame(const QImage &frame);

    /// Emitted when execution is suspended (break/step).
    void suspended(int lineNumber);

    /// Emitted when execution is suspended, after suspended(): the backend's debug tables.
    void debugStateChanged(const DebugState &state);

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

    /// Console output, in batches; may contain terminal escape sequences.
    void consoleOutput(const QString &output);
    /// The program cleared the screen (after the output before it).
    void consoleCleared();
    /// The program waits for a line (ConsoleMode::Lines); answer with provideLine().
    void lineRequested(const QString &prompt);
    /// The program waits for a key and none is queued (ConsoleMode::Keys).
    void keyRequested();

protected:
    void run() override;

private:
    // IBackendHost, called on the worker thread.
    void backendSuspended(int sourceLine) override;
    void backendDebugState(const DebugState &state) override;
    void backendOutput(const QString &text) override;
    void backendCleared() override;
    void backendLineWanted(const QString &prompt) override;
    void backendKeyWanted() override;
    void backendSceneChanged() override;

    ComalBackend *comalBackend() const;
    void prepareRun();

    // Console output is batched: a full-screen program sends thousands of
    // single characters, and one GUI event for each would starve the GUI.
    // Receivers must connect queued, so batches arrive in order.
    void queueOutput(const QString &text);   // program's thread; waits when the buffer is full
    void flushOutput();                      // any thread
    void pollGraphics();                     // any thread: emits graphicsFrame if the picture changed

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
    bool     assembleOnly_{false};
    std::atomic<bool> sceneSignalPending_{false};
    std::atomic<bool> sceneSignalDirty_{false};
    std::atomic<bool> stopping_{false};
    QTimer *outputTimer_;             // GUI thread, active while a program runs
    std::mutex outputMutex_;
    std::condition_variable outputCv_;
    QString output_;                  // guarded by outputMutex_
};
