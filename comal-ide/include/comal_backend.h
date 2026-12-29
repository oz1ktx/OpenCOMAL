#pragma once

#include "language_backend.h"

#include <memory>

namespace comal::runtime { class Interpreter; }
namespace comal::graphics { class Scene; }
class QtIO;

/// COMAL programs and direct commands, on comal::runtime::Interpreter.
///
/// Owns an interpreter with a QtIO for its console, whose output and input
/// requests it reports to the host. Or it uses an external (persistent)
/// interpreter, which keeps definitions between direct commands; the owner of
/// that one wires its QtIO, because it outlives the backend (a SPAWNed
/// procedure may still print).
class ComalBackend final : public ILanguageBackend {
public:
    ComalBackend();
    ~ComalBackend() override;

    BackendRunResult run(const BackendRunContext &ctx) override;
    ConsoleMode consoleMode() const override { return ConsoleMode::Lines; }
    void provideLine(const QString &line) override;

    /// Variables and Call Stack.
    static DebugState debugLayout();

    void prepareRun() override;
    void requestStop() override;
    void requestBreak() override;
    void requestContinue() override;
    void setSingleStep(bool enable) override;
    void setBreakpoints(const std::vector<int> &lines) override;
    bool isSuspended() const override;

    /// Use @p interp, whose I/O is @p io, instead of the backend's own.
    void setExternalInterpreter(std::shared_ptr<comal::runtime::Interpreter> interp, QtIO *io);
    void setGraphicsScene(comal::graphics::Scene *scene);
    const comal::graphics::Scene &graphicsScene() const;
    /// The I/O of the interpreter that runs.
    QtIO *io() const { return external_ ? externalIo_ : io_; }

private:
    comal::runtime::Interpreter *interpreter() const;
    void reportSuspended();

    std::unique_ptr<comal::runtime::Interpreter> interp_;
    QtIO *io_;   // owned by interp_
    std::shared_ptr<comal::runtime::Interpreter> external_;
    QtIO *externalIo_{nullptr};   // owned by external_
};
