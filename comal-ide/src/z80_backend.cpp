#include "z80_backend.h"

#include <QObject>

#include <algorithm>
#include <cctype>

namespace {

QString hex(std::uint16_t value, int width)
{
    return QStringLiteral("%1").arg(value, width, 16, QChar('0')).toUpper();
}

} // namespace

DebugState Z80Backend::debugLayout()
{
    return {
        {QObject::tr("Registers"), {QObject::tr("Register"), QObject::tr("Value")}},
        {QObject::tr("Flags"), {QObject::tr("Flag"), QObject::tr("Value")}},
        {QObject::tr("Memory"), {QObject::tr("Address"), QObject::tr("Hex"), QObject::tr("ASCII")}},
        {QObject::tr("Disassembly"), {QObject::tr("Address"), QObject::tr("Bytes"), QObject::tr("Instruction"),
                                      QObject::tr("Source")}},
    };
}

DebugState Z80Backend::debugState(const Z80DebugSnapshot &snapshot)
{
    DebugState state = debugLayout();

    DebugTable &registers = state[0];
    for (const Z80DebugRegister &reg : snapshot.registers) {
        registers.rows.append({QString::fromStdString(reg.name), hex(reg.value, reg.width) + 'h'});
    }

    DebugTable &flags = state[1];
    for (const Z80DebugFlag &flag : snapshot.flags) {
        flags.rows.append({QString::fromStdString(flag.name), flag.value ? QStringLiteral("1") : QStringLiteral("0")});
    }

    DebugTable &memory = state[2];
    for (std::size_t offset = 0; offset < snapshot.memory.size(); offset += 16) {
        QStringList bytes;
        QString ascii;
        for (std::size_t i = offset; i < offset + 16 && i < snapshot.memory.size(); ++i) {
            const std::uint8_t byte = snapshot.memory[i];
            bytes << hex(byte, 2);
            ascii += std::isprint(byte) ? QChar(byte) : QChar('.');
        }
        const auto address = static_cast<std::uint16_t>(snapshot.memoryStart + offset);
        memory.rows.append({hex(address, 4) + 'h', bytes.join(' '), ascii});
    }

    DebugTable &disassembly = state[3];
    for (const Z80DisassemblyLine &line : snapshot.disassembly) {
        QStringList bytes;
        for (std::uint8_t byte : line.bytes) {
            bytes << hex(byte, 2);
        }
        if (line.current) {
            disassembly.currentRow = static_cast<int>(disassembly.rows.size());
        }
        disassembly.rows.append({hex(line.address, 4) + 'h', bytes.join(' '),
                                 QString::fromStdString(line.instruction),
                                 line.sourceLine > 0 ? QObject::tr("line %1").arg(line.sourceLine) : QString()});
        disassembly.sourceLines.append(std::max(line.sourceLine, 0));
    }
    return state;
}

BackendRunResult Z80Backend::run(const BackendRunContext &ctx)
{
    const comal::cpm::Z80CpmBackend backend;
    comal::cpm::RunRequest request;
    request.commandPrompt = ctx.cpmPrompt;
    request.programPath = ctx.programPath;
    request.sourceText = ctx.source;
    request.hasSourceText = ctx.hasSourceText;
    request.assembleOnly = ctx.assembleOnly;
    request.consoleInput = ctx.directCommand;
    request.consoleInputProvider = ctx.z80InputProvider;
    request.hostDirectory = ctx.cpmDrivePath;
    request.cpmVersion = ctx.cpm3 ? 0x31 : 0x22;
    request.executionControl = ctx.executionControl;
    request.bdosExtensions = {&gsx_};
    // In the IDE the mouse moves the locator; headless runs have only keys.
    gsx_.setPointer(host_ ? static_cast<comal::gsx::IGsxPointer *>(this) : nullptr);
    if (host_) {
        request.consoleInputSource = this;
        request.executionControl = this;
        request.consoleOutputSink = [host = host_](const std::string &text) {
            host->backendOutput(QString::fromStdString(text));
        };
    }
    // In the IDE the Stop button ends runaway programs; only headless
    // callers (tests) keep the default instruction limit.
    if (request.executionControl) {
        request.maxInstructions = 0;
    }
    const comal::cpm::RunResult cpmResult = backend.run(request);

    BackendRunResult result;
    result.ok = cpmResult.ok;
    result.finished = cpmResult.finished;
    result.errorMessage = cpmResult.errorMessage;
    result.errorLine = cpmResult.errorLine;
    result.assemblyAttempted = cpmResult.assemblyAttempted;
    result.assemblyOk = cpmResult.assemblyOk;
    result.assemblyOutputPath = cpmResult.assemblyOutputPath;
    result.assemblyListingPath = cpmResult.assemblyListingPath;
    result.assemblyElapsedSeconds = cpmResult.assemblyElapsedSeconds;
    result.assemblyConsoleOutput = cpmResult.assemblyConsoleOutput;
    result.assemblyDiagnostics = cpmResult.assemblyDiagnostics;
    result.z80RuntimeOutput = cpmResult.z80RuntimeOutput;
    return result;
}

void Z80Backend::prepareRun()
{
    stopRequested_.store(false, std::memory_order_release);
    breakRequested_.store(false, std::memory_order_release);
    singleStep_.store(false, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        paused_ = false;
        allowOneInstruction_ = false;
        pausedAddress_ = 0;
        skipBreakpointAddress_ = std::nullopt;
        keys_.clear();
    }
    resumed_.notify_all();
}

void Z80Backend::requestStop()
{
    stopRequested_.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        paused_ = false;
    }
    resumed_.notify_all();
}

void Z80Backend::requestBreak()
{
    breakRequested_.store(true, std::memory_order_release);
}

void Z80Backend::requestContinue()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!paused_) {
            return;
        }
        paused_ = false;
        allowOneInstruction_ = true;
    }
    resumed_.notify_all();
}

void Z80Backend::setSingleStep(bool enable)
{
    singleStep_.store(enable, std::memory_order_release);
}

void Z80Backend::setBreakpoints(const std::vector<int> &lines)
{
    std::lock_guard<std::mutex> lock(mutex_);
    breakpoints_ = lines;
    std::sort(breakpoints_.begin(), breakpoints_.end());
    breakpoints_.erase(std::unique(breakpoints_.begin(), breakpoints_.end()), breakpoints_.end());
}

bool Z80Backend::isSuspended() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return paused_;
}

void Z80Backend::provideKeys(const QByteArray &keys)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const char ch : keys) {
            keys_.push_back(static_cast<std::uint8_t>(ch));
        }
    }
    resumed_.notify_all();
}

bool Z80Backend::stopRequested() const
{
    return stopRequested_.load(std::memory_order_acquire);
}

bool Z80Backend::shouldPause(std::uint16_t programCounter, int sourceLine)
{
    std::lock_guard<std::mutex> lock(mutex_);

    if (allowOneInstruction_) {
        allowOneInstruction_ = false;
        skipBreakpointAddress_ = std::nullopt;
        return false;
    }
    if (breakRequested_.exchange(false, std::memory_order_acq_rel)) {
        return true;
    }
    if (singleStep_.load(std::memory_order_acquire)) {
        return true;
    }
    if (sourceLine <= 0) {
        return false;
    }
    if (skipBreakpointAddress_ && *skipBreakpointAddress_ == programCounter) {
        skipBreakpointAddress_ = std::nullopt;
        return false;
    }
    skipBreakpointAddress_ = std::nullopt;
    return std::binary_search(breakpoints_.begin(), breakpoints_.end(), sourceLine);
}

void Z80Backend::waitUntilResumed(std::uint16_t programCounter, int sourceLine,
                                  const Z80DebugSnapshot &snapshot)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        paused_ = true;
        pausedAddress_ = programCounter;
        allowOneInstruction_ = false;
    }
    if (host_) {
        host_->backendSuspended(sourceLine);
        host_->backendDebugState(debugState(snapshot));
    }

    std::unique_lock<std::mutex> lock(mutex_);
    resumed_.wait(lock, [this] { return !paused_ || stopRequested_.load(std::memory_order_acquire); });
    if (!stopRequested_.load(std::memory_order_acquire)) {
        skipBreakpointAddress_ = pausedAddress_;
    }
}

bool Z80Backend::keyAvailable()
{
    std::lock_guard<std::mutex> lock(mutex_);
    return !keys_.empty();
}

std::optional<std::uint8_t> Z80Backend::readKey()
{
    std::unique_lock<std::mutex> lock(mutex_);
    if (keys_.empty() && host_) {
        lock.unlock();
        host_->backendKeyWanted();
        lock.lock();
    }
    resumed_.wait(lock, [this] { return !keys_.empty() || stopRequested_.load(std::memory_order_acquire); });
    if (stopRequested_.load(std::memory_order_acquire)) {
        return std::nullopt;   // ends the run
    }
    const std::uint8_t key = keys_.front();
    keys_.pop_front();
    return key;
}

bool Z80Backend::takeGraphicsFrame(QImage &frame)
{
    if (!gsxScreen_.takeChanged())
        return false;
    frame = gsxScreen_.frame();
    return true;
}

void Z80Backend::providePointer(bool over, const QPoint &position, int button)
{
    std::lock_guard<std::mutex> lock(pointerMutex_);
    const comal::gsx::Point p{position.x(), position.y()};
    pointer_ = over ? std::optional<comal::gsx::Point>(p) : std::nullopt;
    if (over && button > 0 && presses_.size() < 16)
        presses_.push_back(Press{button, p});
}

std::optional<comal::gsx::Point> Z80Backend::pointerPosition()
{
    std::lock_guard<std::mutex> lock(pointerMutex_);
    return pointer_;
}

std::optional<comal::gsx::IGsxPointer::Press> Z80Backend::takePointerPress()
{
    std::lock_guard<std::mutex> lock(pointerMutex_);
    if (presses_.empty())
        return std::nullopt;
    const Press press = presses_.front();
    presses_.pop_front();
    return press;
}
