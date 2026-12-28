#pragma once

#include "language_backend.h"

#include <memory>

namespace comal::runtime { class Interpreter; }
namespace comal::graphics { class Scene; }
class QtIO;

/// COMAL programs and direct commands, on comal::runtime::Interpreter.
///
/// Owns an interpreter with a QtIO for its console, or uses an external
/// (persistent) one, which keeps definitions between direct commands.
class ComalBackend final : public ILanguageBackend {
public:
    ComalBackend();
    ~ComalBackend() override;

    BackendRunResult run(const BackendRunContext &ctx) override;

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
