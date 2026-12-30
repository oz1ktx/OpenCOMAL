#pragma once

#include "z80_com_loader.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <QString>
#include <string>
#include <vector>

namespace comal::cpm {

enum class DiagnosticSeverity {
    Error,
    Warning,
    Information,
    Hint,
};

struct AssemblerDiagnostic {
    int line{0};
    int column{0};
    QString message;
    DiagnosticSeverity severity{DiagnosticSeverity::Error};
};

struct AssemblerResult {
    bool ok{false};
    QString outputPath;
    QString listingPath;
    QString consoleOutput;
    std::vector<AssemblerDiagnostic> diagnostics;
};

class IZ80Assembler {
public:
    virtual ~IZ80Assembler() = default;
    virtual AssemblerResult assembleFile(const QString& sourcePath, const QString& outputDirectory) = 0;
};

struct Z80DebugRegister {
    std::string name;
    std::uint16_t value{0};
    int width{4};
};

struct Z80DebugFlag {
    std::string name;
    bool value{false};
};

struct Z80DisassemblyLine {
    std::uint16_t address{0};
    std::vector<std::uint8_t> bytes;
    std::string instruction;
    int sourceLine{0};
    bool current{false};
};

struct Z80DebugSnapshot {
    std::vector<Z80DebugRegister> registers;
    std::vector<Z80DebugFlag> flags;
    std::uint16_t memoryStart{0};
    std::vector<std::uint8_t> memory;
    std::vector<Z80DisassemblyLine> disassembly;
};

class IExecutionControl {
public:
    virtual ~IExecutionControl() = default;
    virtual bool stopRequested() const = 0;
    virtual bool shouldPause(std::uint16_t programCounter, int sourceLine) = 0;
    virtual void waitUntilResumed(std::uint16_t programCounter,
                                  int sourceLine,
                                  const Z80DebugSnapshot& snapshot) = 0;
};

/// The Z80's 64K memory, as a BDOS extension sees it.
class IZ80Memory {
public:
    virtual ~IZ80Memory() = default;
    virtual std::uint8_t read(std::uint16_t address) const = 0;
    virtual void write(std::uint16_t address, std::uint8_t value) = 0;

    std::uint16_t readWord(std::uint16_t address) const
    {
        return static_cast<std::uint16_t>(read(address) | (read(static_cast<std::uint16_t>(address + 1)) << 8));
    }
    void writeWord(std::uint16_t address, std::uint16_t value)
    {
        write(address, static_cast<std::uint8_t>(value & 0xFF));
        write(static_cast<std::uint16_t>(address + 1), static_cast<std::uint8_t>(value >> 8));
    }
};

/// What a BDOS extension may use during a call: memory, and the console.
class IBdosServices : public IZ80Memory {
public:
    /// Text to the console, as if the program had written it with BDOS 2.
    virtual void consoleWrite(const std::string& text) = 0;
    /// A console key is waiting (does not block).
    virtual bool consoleKeyAvailable() = 0;
    /// The next console key, waiting for one. nullopt: there will be none,
    /// and the run ends after the call.
    virtual std::optional<std::uint8_t> consoleReadKey() = 0;
    /// Puts a key read with consoleReadKey back, in front of the others: the
    /// program reads it next. To give back several, give the last one first.
    virtual void consoleUnreadKey(std::uint8_t key) = 0;
    /// The run is being stopped (Stop in the IDE); a call that waits should return.
    virtual bool stopRequested() = 0;
};

/// BDOS functions beyond CP/M's own, such as GSX graphics (function 115),
/// implemented outside this library. Called on the thread that runs the Z80.
class IBdosExtension {
public:
    virtual ~IBdosExtension() = default;
    virtual bool handlesBdosFunction(std::uint8_t function) const = 0;
    /// The call, with DE as the program passed it. Returns HL (A = L, B = H).
    virtual std::uint16_t bdosCall(std::uint8_t function, std::uint16_t de, IBdosServices& services) = 0;
    /// A program is about to start at 0100h (once per program, before its
    /// RSXs are loaded). The extension may change memory, for example to
    /// skip a loader that would load the extension's own code from disk.
    virtual void programStarting(IZ80Memory& /*memory*/) {}
};

/// Character-level console input, as a CP/M console device sees it.
/// Implementations are called from the thread that runs the Z80.
class IConsoleInput {
public:
    virtual ~IConsoleInput() = default;
    /// Non-blocking: is a key waiting? (BDOS 11, BDOS 6 with E=FFh/FEh)
    virtual bool keyAvailable() = 0;
    /// Blocks until a key arrives. std::nullopt means no more input will
    /// come (end of a script/pipe, or a stop request) and ends the run.
    virtual std::optional<std::uint8_t> readKey() = 0;
};

/// One BDOS call, reported after it has been handled.
struct BdosTraceEvent {
    std::uint8_t function{0};
    std::uint16_t de{0};
    std::uint16_t callerAddress{0};   ///< Return address on the Z80 stack.
    std::uint16_t result{0};          ///< HL on return.
    bool supported{true};
    /// For FCB functions, the FCB as it was on entry: drive, name, ex/s2/cr, random record.
    std::string detail;
};

/// One call through the BIOS jump table, reported after it has been handled.
struct BiosTraceEvent {
    int function{0};                  ///< Table index: 0 BOOT, 1 WBOOT, 2 CONST, 3 CONIN, 4 CONOUT... (17-32: CP/M 3)
    std::uint16_t bc{0};
    std::uint16_t callerAddress{0};   ///< Return address on the Z80 stack.
    std::uint8_t a{0};                ///< A on return.
    std::uint16_t hl{0};              ///< HL on return.
};

struct RunRequest {
    /// Start the CP/M command prompt (the CCP) instead of a program. Warm
    /// boots return to the prompt; its EXIT command ends the run.
    /// programPath is not used, and hostDirectory defaults to the working directory.
    bool commandPrompt{false};
    QString programPath;
    QString sourceText;
    bool hasSourceText{false};
    /// Assemble programPath (or sourceText) without running it, and put the
    /// result next to the source as NAME.COM, where the CP/M prompt finds it.
    /// RunResult::assemblyOutputPath is then that file.
    bool assembleOnly{false};
    /// Command-line arguments as typed after the program name at a CP/M
    /// prompt. Used to build the command tail at 0080h and the default
    /// FCBs at 005Ch/006Ch, as the CCP would.
    QString commandTail;
    /// Pre-supplied console input. Used only when consoleInputSource is null.
    QString consoleInput;
    /// Called for more input once consoleInput is used up (line-based, blocking).
    /// Used only when consoleInputSource is null.
    std::function<std::string()> consoleInputProvider;
    /// Character-level input; when set it replaces consoleInput and consoleInputProvider.
    IConsoleInput* consoleInputSource{nullptr};
    /// BDOS functions the CP/M emulation does not have itself (GSX).
    std::vector<IBdosExtension*> bdosExtensions;
    std::function<void(const std::string&)> consoleOutputSink;
    QString hostDirectory;
    IExecutionControl* executionControl{nullptr};
    /// Stop with an error after this many instructions; 0 means no limit.
    std::size_t maxInstructions{kDefaultMaxInstructions};
    std::function<void(const BdosTraceEvent&)> bdosTrace;
    std::function<void(const BiosTraceEvent&)> biosTrace;
    /// Reported by BDOS 12 and in the SCB: 0x22 (CP/M 2.2), or 0x31 for
    /// programs that require CP/M 3.
    std::uint8_t cpmVersion{0x22};

    static constexpr std::size_t kDefaultMaxInstructions = 2'000'000;
};

struct RunResult {
    bool ok{true};
    bool finished{true};
    QString errorMessage;
    int errorLine{0};
    bool assemblyAttempted{false};
    bool assemblyOk{false};
    QString assemblyOutputPath;
    QString assemblyListingPath;
    double assemblyElapsedSeconds{0.0};
    QString assemblyConsoleOutput;
    std::vector<AssemblerDiagnostic> assemblyDiagnostics;
    QString z80RuntimeOutput;
    /// How the program ended, e.g. "warm boot (JP 0000h)", "BDOS 0", "console input ended".
    QString exitDescription;
    std::size_t instructionCount{0};
    /// Set by the program with CP/M 3 BDOS 108: FF00h-FFFEh means it failed.
    std::uint16_t programReturnCode{0};
};

class SjasmplusAssembler final : public IZ80Assembler {
public:
    AssemblerResult assembleFile(const QString& sourcePath, const QString& outputDirectory) override;
};

class Z80CpmBackend final {
public:
    RunResult run(const RunRequest& request) const;
};

} // namespace comal::cpm
