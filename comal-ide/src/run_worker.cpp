#include "run_worker.h"

#include "comal_backend.h"
#include "comal_scene_model.h"
#include <QTimer>
#include <utility>

namespace {

// 4K characters (two full screens) every 10 ms is faster than anyone can
// read, slow enough for the terminal widget, and keeps Stop responsive.
constexpr int kOutputIntervalMs = 10;
constexpr qsizetype kOutputBufferSize = 4096;

} // namespace

RunWorker::RunWorker(QObject *parent)
    : QThread(parent)
    , outputTimer_(new QTimer(this))
{
    outputTimer_->setInterval(kOutputIntervalMs);
    connect(outputTimer_, &QTimer::timeout, this, &RunWorker::flushOutput);
    connect(outputTimer_, &QTimer::timeout, this, &RunWorker::pollGraphics);
    connect(this, &QThread::started, this, [this]() {
        if (isRunning())
            outputTimer_->start();
    });
    connect(this, &QThread::finished, outputTimer_, &QTimer::stop);
    qRegisterMetaType<DebugState>("DebugState");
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

ConsoleMode RunWorker::consoleMode() const
{
    return backend_ ? backend_->consoleMode() : ConsoleMode::Lines;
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
        std::lock_guard<std::mutex> lock(outputMutex_);
    }
    outputCv_.notify_all();   // a program waiting to print must see the stop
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

void RunWorker::provideKeys(const QByteArray &keys)
{
    if (backend_)
        backend_->provideKeys(keys);
}

void RunWorker::providePointer(bool over, const QPoint &position, int button)
{
    if (backend_)
        backend_->providePointer(over, position, button);
}

void RunWorker::provideLine(const QString &line)
{
    if (backend_)
        backend_->provideLine(line);
}

void RunWorker::queueOutput(const QString &text)
{
    std::unique_lock<std::mutex> lock(outputMutex_);
    outputCv_.wait(lock, [this] {
        return output_.size() < kOutputBufferSize || stopping_.load(std::memory_order_acquire);
    });
    output_ += text;
}

void RunWorker::pollGraphics()
{
    QImage frame;
    if (backend_ && backend_->takeGraphicsFrame(frame))
        emit graphicsFrame(frame);
}

void RunWorker::flushOutput()
{
    {
        // Emitting under the lock keeps batches in order between the timer
        // and the program's thread; receivers must not wait for the worker.
        std::lock_guard<std::mutex> lock(outputMutex_);
        if (output_.isEmpty()) {
            return;
        }
        emit consoleOutput(std::exchange(output_, QString()));
    }
    outputCv_.notify_all();
}

void RunWorker::run()
{
    if (!backend_) {
        emit errorOccurred("Unsupported language selected.", 0);
        return;
    }

    if (needsBuild(programPath_) && language_ == LanguageId::Z80Assembly)
        emit assemblyStarted(programPath_);

    BackendRunContext ctx;
    ctx.source = source_;
    ctx.hasSourceText = true;
    ctx.directCommand = directCmd_;
    ctx.programPath = programPath_;
    ctx.cpmDrivePath = cpmDrivePath_;
    ctx.cpmPrompt = cpmPrompt_;
    ctx.cpm3 = cpm3_;
    ctx.assembleOnly = assembleOnly_;
    const BackendRunResult result = backend_->run(ctx);

    flushOutput();   // everything the program printed comes before finished()
    pollGraphics();  // and the last picture it drew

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
        emit consoleOutput(result.z80RuntimeOutput);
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

void RunWorker::backendDebugState(const DebugState &state)
{
    emit debugStateChanged(state);
}

void RunWorker::backendOutput(const QString &text)
{
    queueOutput(text);
}

void RunWorker::backendCleared()
{
    flushOutput();   // what was printed before the clear comes first
    emit consoleCleared();
}

void RunWorker::backendLineWanted(const QString &prompt)
{
    flushOutput();   // the prompt must be on the screen before the line is edited
    emit lineRequested(prompt);
}

void RunWorker::backendKeyWanted()
{
    emit keyRequested();
}

void RunWorker::backendSceneChanged()
{
    queueSceneChanged();
}
