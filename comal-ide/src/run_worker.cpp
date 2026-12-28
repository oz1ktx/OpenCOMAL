#include "run_worker.h"

#include "comal_backend.h"
#include "comal_scene_model.h"
#include "qt_io.h"
#include <QTimer>
#include <QVariantMap>
#include <cctype>
#include <utility>

namespace {

// 4K characters (two full screens) every 10 ms is faster than anyone can
// read, slow enough for the terminal widget, and keeps Stop responsive.
constexpr int kZ80OutputIntervalMs = 10;
constexpr qsizetype kZ80OutputBufferSize = 4096;

QString formatHex(std::uint16_t value, int width)
{
    return QString("%1").arg(value, width, 16, QChar('0')).toUpper();
}

QVariantList makeRegisterList(const Z80DebugSnapshot& snapshot)
{
    QVariantList list;
    for (const Z80DebugRegister& reg : snapshot.registers) {
        QVariantMap map;
        map["name"] = QString::fromStdString(reg.name);
        map["value"] = QString("%1h").arg(formatHex(reg.value, reg.width));
        list.append(map);
    }
    return list;
}

QVariantList makeFlagList(const Z80DebugSnapshot& snapshot)
{
    QVariantList list;
    for (const Z80DebugFlag& flag : snapshot.flags) {
        QVariantMap map;
        map["name"] = QString::fromStdString(flag.name);
        map["value"] = flag.value ? "1" : "0";
        list.append(map);
    }
    return list;
}

QVariantList makeMemoryRows(const Z80DebugSnapshot& snapshot)
{
    QVariantList rows;
    for (std::size_t offset = 0; offset < snapshot.memory.size(); offset += 16) {
        QString hexBytes;
        QString ascii;
        const std::uint16_t address =
            static_cast<std::uint16_t>(snapshot.memoryStart + static_cast<std::uint16_t>(offset));
        for (std::size_t i = 0; i < 16 && offset + i < snapshot.memory.size(); ++i) {
            const std::uint8_t byte = snapshot.memory[offset + i];
            if (!hexBytes.isEmpty()) {
                hexBytes += ' ';
            }
            hexBytes += formatHex(byte, 2);
            ascii += std::isprint(byte) ? QChar(byte) : QChar('.');
        }

        QVariantMap map;
        map["address"] = QString("%1h").arg(formatHex(address, 4));
        map["hex"] = hexBytes;
        map["ascii"] = ascii;
        rows.append(map);
    }
    return rows;
}

QVariantList makeDisassemblyRows(const Z80DebugSnapshot& snapshot)
{
    QVariantList rows;
    for (const Z80DisassemblyLine& line : snapshot.disassembly) {
        QStringList byteParts;
        for (std::uint8_t byte : line.bytes) {
            byteParts.push_back(formatHex(byte, 2));
        }
        QVariantMap map;
        map["address"] = QString("%1h").arg(formatHex(line.address, 4));
        map["bytes"] = byteParts.join(' ');
        map["instruction"] = QString::fromStdString(line.instruction);
        map["source"] = line.sourceLine > 0 ? QString("line %1").arg(line.sourceLine) : QString();
        map["current"] = line.current;
        rows.append(map);
    }
    return rows;
}

} // namespace

RunWorker::RunWorker(QObject *parent)
    : QThread(parent)
    , z80OutputTimer_(new QTimer(this))
{
    z80OutputTimer_->setInterval(kZ80OutputIntervalMs);
    connect(z80OutputTimer_, &QTimer::timeout, this, &RunWorker::flushZ80Output);
    connect(this, &QThread::started, this, [this]() {
        if (language_ == LanguageId::Z80Assembly && isRunning())
            z80OutputTimer_->start();
    });
    connect(this, &QThread::finished, z80OutputTimer_, &QTimer::stop);
    setLanguage(LanguageId::Comal);
}

RunWorker::~RunWorker()
{
    if (isRunning()) {
        requestStop();
        wait();
    }
}

ComalBackend *RunWorker::comalBackend() const
{
    return language_ == LanguageId::Comal ? static_cast<ComalBackend *>(backend_.get()) : nullptr;
}

void RunWorker::setLanguage(LanguageId language)
{
    if (backend_ && language == language_) {
        return;
    }
    language_ = language;
    backend_ = BackendFactory::createBackend(language);
    if (!backend_) {
        return;
    }
    backend_->setHost(this);
    if (ComalBackend *comal = comalBackend()) {
        if (externalInterp_)
            comal->setExternalInterpreter(externalInterp_, externalIo_);
        if (scene_)
            comal->setGraphicsScene(scene_);
    }
}

void RunWorker::setExternalInterpreter(std::shared_ptr<comal::runtime::Interpreter> interp, QtIO *io)
{
    externalInterp_ = std::move(interp);
    externalIo_ = io;
    if (ComalBackend *comal = comalBackend())
        comal->setExternalInterpreter(externalInterp_, externalIo_);
}

void RunWorker::setGraphicsScene(comal::graphics::Scene* scene)
{
    scene_ = scene;
    if (ComalBackend *comal = comalBackend())
        comal->setGraphicsScene(scene);
}

QtIO *RunWorker::io() const
{
    const ComalBackend *comal = comalBackend();
    return comal ? comal->io() : nullptr;
}

const comal::graphics::Scene& RunWorker::graphicsScene() const
{
    if (const ComalBackend *comal = comalBackend())
        return comal->graphicsScene();
    static const comal::graphics::Scene empty;
    return scene_ ? *scene_ : empty;
}

void RunWorker::queueSceneChanged()
{
    if (sceneSignalPending_.exchange(true, std::memory_order_acq_rel)) {
        sceneSignalDirty_.store(true, std::memory_order_release);
        return;
    }
    emit sceneChanged();
}

void RunWorker::onSceneRendered()
{
    if (sceneSignalDirty_.exchange(false, std::memory_order_acq_rel)) {
        emit sceneChanged();
        return;
    }
    sceneSignalPending_.store(false, std::memory_order_release);
}

void RunWorker::prepareRun()
{
    stopping_.store(false, std::memory_order_release);
    if (backend_)
        backend_->prepareRun();
    sceneSignalPending_.store(false, std::memory_order_release);
    sceneSignalDirty_.store(false, std::memory_order_release);
}

void RunWorker::setSource(const QString &source)
{
    source_ = source;
    directCmd_.clear();
    prepareRun();
}

void RunWorker::setDirectCommand(const QString &command)
{
    directCmd_ = command;
    source_.clear();
    prepareRun();
}

void RunWorker::setProgramPath(const QString &programPath)
{
    programPath_ = programPath;
}

void RunWorker::setCpmDrivePath(const QString &cpmDrivePath)
{
    cpmDrivePath_ = cpmDrivePath;
}

void RunWorker::requestStop()
{
    stopping_.store(true, std::memory_order_release);
    if (backend_)
        backend_->requestStop();
    {
        std::lock_guard<std::mutex> lock(z80OutputMutex_);
    }
    z80OutputCv_.notify_all();   // a program waiting to print must see the stop
}

void RunWorker::requestBreak()
{
    if (backend_)
        backend_->requestBreak();
}

void RunWorker::requestContinue()
{
    if (backend_)
        backend_->requestContinue();
}

void RunWorker::setSingleStep(bool enable)
{
    if (backend_)
        backend_->setSingleStep(enable);
}

void RunWorker::setBreakpoints(const std::vector<int> &lines)
{
    if (backend_)
        backend_->setBreakpoints(lines);
}

bool RunWorker::isSuspended() const
{
    return backend_ && backend_->isSuspended();
}

void RunWorker::provideZ80Keys(const QByteArray &keys)
{
    if (backend_)
        backend_->provideKeys(keys);
}

void RunWorker::queueZ80Output(const QString &text)
{
    std::unique_lock<std::mutex> lock(z80OutputMutex_);
    z80OutputCv_.wait(lock, [this] {
        return z80Output_.size() < kZ80OutputBufferSize || stopping_.load(std::memory_order_acquire);
    });
    z80Output_ += text;
}

void RunWorker::flushZ80Output()
{
    {
        // Emitting under the lock keeps batches in order between the timer
        // and the final flush; receivers must not wait for the worker.
        std::lock_guard<std::mutex> lock(z80OutputMutex_);
        if (z80Output_.isEmpty()) {
            return;
        }
        emit z80RuntimeOutput(std::exchange(z80Output_, QString()));
    }
    z80OutputCv_.notify_all();
}

void RunWorker::run()
{
    if (!backend_) {
        emit errorOccurred("Unsupported language selected.", 0);
        return;
    }

    // Emit assemblyStarted signal for Z80 assembly files
    const QString lowerPath = programPath_.toLower();
    if ((lowerPath.endsWith(".asm") || lowerPath.endsWith(".z80") || lowerPath.endsWith(".s")) 
        && language_ == LanguageId::Z80Assembly) {
        emit assemblyStarted(programPath_);
    }

    BackendRunContext ctx;
    ctx.source = source_;
    ctx.hasSourceText = true;
    ctx.directCommand = directCmd_;
    ctx.programPath = programPath_;
    ctx.cpmDrivePath = cpmDrivePath_;
    ctx.cpmPrompt = cpmPrompt_;
    ctx.cpm3 = cpm3_;
    const BackendRunResult result = backend_->run(ctx);

    flushZ80Output();   // everything the program printed comes before finished()

    // Emit assembly signals if assembly was attempted (Z80 only)
    if (result.assemblyAttempted) {
        if (!result.assemblyOk) {
            emit assemblyFailed(result.errorMessage, result.errorLine, result.assemblyConsoleOutput);
            if (!result.ok) {
                emit errorOccurred(result.errorMessage, result.errorLine);
                return;
            }
        } else {
            emit assemblySucceeded(result.assemblyOutputPath, result.assemblyListingPath, 
                                   result.assemblyElapsedSeconds, result.assemblyConsoleOutput);
        }
    }

    if (!result.z80RuntimeOutput.isEmpty()) {
        emit z80RuntimeOutput(result.z80RuntimeOutput);
    }
    if (!result.finished && !result.ok) {
        emit errorOccurred(result.errorMessage, result.errorLine);
        return;
    }
    emit finished();
}

void RunWorker::backendSuspended(int sourceLine)
{
    emit suspended(sourceLine);
}

void RunWorker::backendComalState(const QVariantList &variables, const QVariantList &frames)
{
    emit variablesChanged(variables);
    emit callStackChanged(frames);
}

void RunWorker::backendZ80State(const Z80DebugSnapshot &snapshot)
{
    emit variablesChanged({});
    emit callStackChanged({});
    emit z80RegistersChanged(makeRegisterList(snapshot));
    emit z80FlagsChanged(makeFlagList(snapshot));
    emit z80MemoryChanged(makeMemoryRows(snapshot));
    emit z80DisassemblyChanged(makeDisassemblyRows(snapshot));
}

void RunWorker::backendOutput(const QString &text)
{
    queueZ80Output(text);
}

void RunWorker::backendKeyWanted()
{
    emit z80InputRequested();
}

void RunWorker::backendSceneChanged()
{
    queueSceneChanged();
}
