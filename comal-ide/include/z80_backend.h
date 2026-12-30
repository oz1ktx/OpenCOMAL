#pragma once

#include "language_backend.h"
#include "comal_gsx_raster.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <vector>

/// Z80 assembly and CP/M .COM programs, on comal::cpm::Z80CpmBackend.
///
/// With a host (the IDE), the backend controls the run itself: breakpoints,
/// Break, single steps and Stop, and it reads the console key by key from
/// provideKeys(). Without one (headless tests), it uses the context's
/// executionControl and z80InputProvider and returns the output in the result.
class Z80Backend final : public ILanguageBackend,
                         private IBackendExecutionControl,
                         private IBackendConsoleInput,
                         private comal::gsx::IGsxPointer {
public:
    BackendRunResult run(const BackendRunContext &ctx) override;
    ConsoleMode consoleMode() const override { return ConsoleMode::Keys; }

    /// Registers, Flags, Memory and Disassembly.
    static DebugState debugLayout();
    /// @p snapshot as filled-in debugLayout() tables.
    static DebugState debugState(const Z80DebugSnapshot &snapshot);

    void prepareRun() override;
    void requestStop() override;
    void requestBreak() override;
    void requestContinue() override;
    void setSingleStep(bool enable) override;
    void setBreakpoints(const std::vector<int> &lines) override;
    bool isSuspended() const override;
    void provideKeys(const QByteArray &keys) override;
    /// The GSX screen (BDOS 115), when the program has drawn since the last call.
    bool takeGraphicsFrame(QImage &frame) override;
    /// The mouse is the GSX locator's pointer.
    void providePointer(bool over, const QPoint &position, int button) override;

private:
    // IExecutionControl, called by the Z80 run loop.
    bool stopRequested() const override;
    bool shouldPause(std::uint16_t programCounter, int sourceLine) override;
    void waitUntilResumed(std::uint16_t programCounter, int sourceLine,
                          const Z80DebugSnapshot &snapshot) override;
    // IGsxPointer, called by the GSX locator on the run's thread.
    std::optional<comal::gsx::Point> pointerPosition() override;
    std::optional<Press> takePointerPress() override;
    // IConsoleInput, called by the BDOS.
    bool keyAvailable() override;
    std::optional<std::uint8_t> readKey() override;

    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> breakRequested_{false};
    std::atomic<bool> singleStep_{false};
    mutable std::mutex mutex_;
    std::condition_variable resumed_;
    // Guarded by mutex_:
    std::vector<int> breakpoints_;          // source lines, sorted
    bool paused_{false};
    bool allowOneInstruction_{false};       // the instruction after a pause runs
    std::uint16_t pausedAddress_{0};
    std::optional<std::uint16_t> skipBreakpointAddress_;
    std::deque<std::uint8_t> keys_;
    // GSX graphics: drawn on the run's thread, read by takeGraphicsFrame().
    comal::gsx::RasterGsxDevice gsxScreen_;
    comal::gsx::GsxExtension gsx_{gsxScreen_};
    std::mutex pointerMutex_;
    std::optional<comal::gsx::Point> pointer_;   // guarded by pointerMutex_
    std::deque<Press> presses_;                  // guarded by pointerMutex_
};
