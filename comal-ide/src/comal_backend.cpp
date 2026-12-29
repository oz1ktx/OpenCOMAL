#include "comal_backend.h"

#include "comal_error.h"
#include "comal_interpreter.h"
#include "comal_scene_model.h"
#include "comal_sound.h"
#include "qt_io.h"

#include <exception>

using namespace comal::runtime;

ComalBackend::ComalBackend()
    : interp_(std::make_unique<Interpreter>())
    , io_(new QtIO)
{
    interp_->setIO(std::unique_ptr<IOInterface>(io_));
    interp_->setSceneChangedCallback([this] {
        if (host_) host_->backendSceneChanged();
    });
    interp_->setSuspendCallback([this] { reportSuspended(); });

    // The interpreter's console, reported on the thread that prints.
    QObject::connect(io_, &QtIO::textOutput, [this](const QString &text) {
        if (host_) host_->backendOutput(text);
    });
    QObject::connect(io_, &QtIO::cursorMoved, [this](int row, int column) {
        if (host_) host_->backendOutput(QStringLiteral("\x1b[%1;%2H").arg(row).arg(column));
    });
    QObject::connect(io_, &QtIO::screenCleared, [this] {
        if (host_) host_->backendCleared();
    });
    QObject::connect(io_, &QtIO::inputRequested, [this](const QString &prompt) {
        if (host_) host_->backendLineWanted(prompt);
    });
}

void ComalBackend::provideLine(const QString &line)
{
    io()->provideInput(line);
}

ComalBackend::~ComalBackend()
{
    if (external_) {
        external_->setSceneChangedCallback(nullptr);   // it outlives this backend
    }
}

Interpreter *ComalBackend::interpreter() const
{
    return external_ ? external_.get() : interp_.get();
}

void ComalBackend::setExternalInterpreter(std::shared_ptr<Interpreter> interp, QtIO *io)
{
    if (external_ && external_ != interp) {
        external_->setSceneChangedCallback(nullptr);
    }
    external_ = std::move(interp);
    externalIo_ = io;
    if (external_) {
        external_->setSceneChangedCallback([this] {
            if (host_) host_->backendSceneChanged();
        });
    }
}

void ComalBackend::setGraphicsScene(comal::graphics::Scene *scene)
{
    interpreter()->setGraphicsScene(scene);
}

const comal::graphics::Scene &ComalBackend::graphicsScene() const
{
    return interpreter()->graphicsScene();
}

DebugState ComalBackend::debugLayout()
{
    return {
        {QObject::tr("Variables"), {QObject::tr("Name"), QObject::tr("Type"), QObject::tr("Value"), QObject::tr("Scope")}},
        {QObject::tr("Call Stack"), {QObject::tr("Frame"), QObject::tr("Location")}},
    };
}

void ComalBackend::reportSuspended()
{
    if (!host_) {
        return;
    }
    Interpreter *interp = interpreter();
    host_->backendSuspended(interp->curline ? interp->curline->lineNumber() : 0);

    DebugState state = debugLayout();
    DebugTable &variables = state[0];
    for (const auto &var : interp->getVariables()) {
        variables.rows.append({QString::fromStdString(var.name), QString::fromStdString(var.type),
                               QString::fromStdString(var.value), QString::fromStdString(var.scope)});
    }
    DebugTable &stack = state[1];
    int index = 0;
    for (const auto &frame : interp->getCallStack()) {
        stack.rows.append({QStringLiteral("#%1 %2").arg(index++).arg(QString::fromStdString(frame.name)),
                           QObject::tr("line %1").arg(frame.line)});
        stack.sourceLines.append(frame.line);
    }
    stack.currentRow = stack.rows.isEmpty() ? -1 : 0;   // the top of the stack
    host_->backendDebugState(state);
}

BackendRunResult ComalBackend::run(const BackendRunContext &ctx)
{
    BackendRunResult result;
    Interpreter *interp = interpreter();
    try {
        if (!ctx.directCommand.isEmpty()) {
            interp->executeDirect(ctx.directCommand.toStdString());
        } else {
            interp->resetRunState();
            interp->loadSource(ctx.source.toStdString());
            interp->run();
        }
    } catch (const StopSignal &) {
    } catch (const EndSignal &) {
    } catch (const EscapeSignal &) {
    } catch (const ComalError &e) {
        result.ok = false;
        result.finished = false;
        result.errorMessage = QString::fromStdString(e.what());
        result.errorLine = static_cast<int>(e.line());
    } catch (const std::exception &e) {
        result.ok = false;
        result.finished = false;
        result.errorMessage = QString::fromUtf8(e.what());
    }
    return result;
}

void ComalBackend::prepareRun()
{
    // The persistent interpreter is reused: forget a Stop or Break of the last command.
    interpreter()->interrupt().reset();
    interpreter()->resume();
    io()->resetInput();
}

void ComalBackend::requestStop()
{
    Interpreter *interp = interpreter();
    interp->setSingleStep(false);   // so it does not suspend again
    interp->resume();               // a suspended program must wake to see the interrupt
    interp->interrupt().request();
    io()->cancelInput();            // ends INPUT
    if (auto *player = comal::sound::Player::existing())
        player->stop();             // also PLAY ... NOWAIT
}

void ComalBackend::requestBreak()
{
    // A cooperative pause before the next statement. An INPUT that is
    // waiting for the user is completed first.
    interpreter()->suspend();
}

void ComalBackend::requestContinue()
{
    interpreter()->resume();
}

void ComalBackend::setSingleStep(bool enable)
{
    interpreter()->setSingleStep(enable);
}

void ComalBackend::setBreakpoints(const std::vector<int> &lines)
{
    interpreter()->setBreakpoints(lines);
}

bool ComalBackend::isSuspended() const
{
    return interpreter()->isSuspended();
}
