#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <QByteArray>
#include <QImage>
#include <QPoint>
#include <QString>
#include <QVariantList>
#include <string>
#include <vector>
#include "comal_cpm_backend.h"
#include "debug_state.h"
#include "language_profile.h"


using DiagnosticSeverity = comal::cpm::DiagnosticSeverity;
using AssemblerDiagnostic = comal::cpm::AssemblerDiagnostic;
using AssemblerResult = comal::cpm::AssemblerResult;
using IZ80Assembler = comal::cpm::IZ80Assembler;
using Z80DebugRegister = comal::cpm::Z80DebugRegister;
using Z80DebugFlag = comal::cpm::Z80DebugFlag;
using Z80DisassemblyLine = comal::cpm::Z80DisassemblyLine;
using Z80DebugSnapshot = comal::cpm::Z80DebugSnapshot;
using IBackendExecutionControl = comal::cpm::IExecutionControl;
using IBackendConsoleInput = comal::cpm::IConsoleInput;

struct BackendRunContext {
    QString source;
    bool hasSourceText{false};
    QString directCommand;
    QString programPath;
    QString cpmDrivePath;
    /// Headless Z80 runs (tests): console input as a string provider. In the
    /// IDE the Z80 backend reads keys given to provideKeys().
    std::function<std::string()> z80InputProvider;
    /// Headless Z80 runs (tests): breakpoint control. In the IDE the Z80
    /// backend controls the run itself.
    IBackendExecutionControl *executionControl{nullptr};
    /// Start the CP/M command prompt instead of programPath.
    bool cpmPrompt{false};
    /// Assemble programPath without running it; the .COM goes next to the source.
    bool assembleOnly{false};
    /// Report CP/M 3.1 (BDOS 12) instead of 2.2, for programs that require CP/M 3.
    bool cpm3{false};
};

struct BackendRunResult {
    bool ok{true};
    bool finished{true};
    QString errorMessage;
    int errorLine{0};
    // Assembly phase results (Z80 only)
    bool assemblyAttempted{false};
    bool assemblyOk{false};
    QString assemblyOutputPath;
    QString assemblyListingPath;
    double assemblyElapsedSeconds{0.0};
    QString assemblyConsoleOutput;  // Raw stdout/stderr from sjasmplus
    std::vector<AssemblerDiagnostic> assemblyDiagnostics;
    // Z80 runtime output, when no host takes it as it comes (headless runs)
    QString z80RuntimeOutput;
};

/// How a backend's programs read the console.
enum class ConsoleMode {
    Lines,   ///< whole lines, edited in the terminal before Return (COMAL INPUT)
    Keys,    ///< key by key, the terminal is the program's keyboard (CP/M console)
};

/// What a backend reports while it runs. Called on the thread that runs the
/// backend; implemented by RunWorker.
class IBackendHost {
public:
    virtual ~IBackendHost() = default;
    /// Execution paused at @p sourceLine (0 if unknown).
    virtual void backendSuspended(int sourceLine) = 0;
    /// The debug state at a pause, reported after backendSuspended().
    virtual void backendDebugState(const DebugState &state) = 0;
    /// Console output, including terminal escape sequences.
    virtual void backendOutput(const QString &text) = 0;
    /// The program cleared the screen.
    virtual void backendCleared() = 0;
    /// The program waits for a line (ConsoleMode::Lines); answer with provideLine().
    /// @p prompt is the text already shown before it.
    virtual void backendLineWanted(const QString &prompt) = 0;
    /// The program waits for a key and none is queued (ConsoleMode::Keys).
    virtual void backendKeyWanted() = 0;
    /// The graphics scene changed (COMAL DRAW).
    virtual void backendSceneChanged() = 0;
};

/// Runs programs of one language and controls a run. run() executes on a
/// worker thread; the control functions are called from the GUI thread while
/// it runs, or before it starts.
class ILanguageBackend {
public:
    virtual ~ILanguageBackend() = default;
    virtual BackendRunResult run(const BackendRunContext &ctx) = 0;
    virtual ConsoleMode consoleMode() const = 0;

    void setHost(IBackendHost *host) { host_ = host; }

    /// A new run is about to start: forget a Stop or Break of the last one.
    virtual void prepareRun() {}
    virtual void requestStop() {}
    virtual void requestBreak() {}
    virtual void requestContinue() {}
    virtual void setSingleStep(bool /*enable*/) {}
    virtual void setBreakpoints(const std::vector<int> & /*lines*/) {}
    virtual bool isSuspended() const { return false; }
    /// Keys typed in the console (ConsoleMode::Keys).
    virtual void provideKeys(const QByteArray & /*keys*/) {}
    /// The mouse over the Graphics panel's picture, in its pixels: moved
    /// (@p button 0) or pressed (1 left, 2 right). @p over is false when it left.
    virtual void providePointer(bool /*over*/, const QPoint & /*position*/, int /*button*/) {}
    /// The line asked for with backendLineWanted() (ConsoleMode::Lines).
    virtual void provideLine(const QString & /*line*/) {}
    /// A picture the program drew (CP/M GSX), when it changed since the last
    /// call. Called from the GUI thread while the backend runs.
    virtual bool takeGraphicsFrame(QImage & /*frame*/) { return false; }

protected:
    IBackendHost *host_{nullptr};
};

/// Factory for creating language backends based on language ID.
class BackendFactory {
public:
    /// Create a backend adapter for the specified language.
    /// Returns nullptr if language is not supported.
    static std::unique_ptr<ILanguageBackend> createBackend(LanguageId language);

    /// The debug tables of @p language's backend, without rows.
    static DebugState debugLayout(LanguageId language);
};
