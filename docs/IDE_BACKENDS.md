# IDE backends: separating COMAL and Z80/CP/M

The IDE runs two kinds of program: COMAL (the interpreter in `libcomal-runtime`) and Z80 assembly or CP/M
`.COM` files (`libcomal-cpm`). The two engines are already separate libraries. The IDE around them is not:
the language is decided by branches spread through `main_window.cpp` and `run_worker.cpp`.

This document records a survey of those branches (December 2026) and the plan to move them into one
backend per language, so the main window and run worker no longer check which language runs. Once that
is done, a COMAL-only and a Z80-only IDE can be built from the same parts if wanted, but nothing here
requires that.

## Starting point

| Piece | State |
|---|---|
| `LanguageId`, `detectLanguageFromFilePath()` | Used everywhere; the one real abstraction |
| `ILanguageBackend` | Only `run()`. Stop, pause, step, breakpoints and input live outside it |
| `LanguageProfile` / `getLanguageProfile()` | Never called; its fields duplicate checks made elsewhere |
| `IDebugAdapter` (`debug_adapter.cpp`) | Never used |
| `BackendRunContext` / `BackendRunResult` | One struct holding the fields of both languages |

## The branches, grouped by what a backend would supply

1. **Execution control** (`run_worker.cpp`). `requestStop`, `requestBreak`, `requestContinue`,
   `setSingleStep`, `setBreakpoints` and `isSuspended` were each `if (Z80) … else …`. COMAL control calls the
   interpreter; the Z80 pause/step/breakpoint state machine (about 150 lines) lived in the worker. The worker
   created a COMAL interpreter even for Z80 runs.
2. **Console mode.** COMAL reads lines through `QtIO` signals and writes through `QtIO::textOutput`. Z80
   reads keys from a queue and writes batched output with a timer, with the terminal as a raw keyboard.
3. **Debug state when paused.** COMAL sends variables and the call stack; Z80 sends registers, flags, memory
   and disassembly, formatted by four helpers in the worker. The debug panel has fixed tabs for both and
   shows those of the current language (`DebugPanel::setLanguage`).
4. **Build step** (assembler only). `assemblyStarted` is decided by a file-extension check in `run()`;
   three result signals, three main window slots, the Assembly Output dock, Assemble and Rebuild. Rebuild
   deletes `.opencomal-build`. Assemble assembles without running and writes `NAME.COM` next to the source.
5. **Run setup** (`main_window.cpp`). `onRun()` and `startSingleStepRun()` are near copies. Every run,
   COMAL included, is given the CP/M drive and CP/M 3 setting. Z80 runs raise the console dock. Direct
   commands and the persistent interpreter and scene are COMAL only. The CP/M prompt has its own run setup.
6. **Menu, toolbar, settings, help.** Assemble/Rebuild visibility uses its own copy of the extension check;
   "CP/M Command Prompt" is in the Program menu; the CP/M settings are read from `QSettings` in the main
   window; help shows COMAL keyword help or an assembler placeholder; LSP is COMAL only. "COMAL Quick
   Reference", "About" and "Find/Replace" do nothing.
7. **Editor** (`code_editor_panel.cpp`). Lexer, formatter, LSP on or off and the `.COM` preview are already
   separate functions chosen by language, ready to move behind a profile.

## Target shape

- **Backend session**, run on the worker thread: `run`, plus `stop`, `pause`, `resume`, `step` and
  `setBreakpoints` from the GUI thread. It reports output, input requests (a line or a key), "paused at
  line N", and finished or error to the worker through `IBackendHost`.
- **Generic debug state**: when paused, a backend reports named tables (title, column headers, rows). The
  debug panel builds its tabs from them and no longer knows what a register is.
- **Backend UI description**, on the GUI thread: file extensions, lexer, formatter, LSP, help source,
  console mode, extra actions (Assemble/Rebuild, CP/M prompt), extra docks (Assembly Output) and a settings
  page. This is what `LanguageProfile` was meant to be.

## Steps

Each step is committed on its own with all tests passing.

1. **Execution control into the backends.** ✅ `ComalBackend` (`comal_backend.cpp`) owns the interpreter and
   `QtIO` and implements stop/break/continue/step/breakpoints on it. `Z80Backend` (`z80_backend.cpp`) owns the
   pause/step/breakpoint state machine and the key queue. `RunWorker` forwards control calls to the backend
   and implements `IBackendHost`; it no longer creates an interpreter for Z80 runs.
2. **Generic debug tables.** ✅ A backend describes its debug state as `DebugTable`s (`debug_state.h`): title,
   columns, rows, optional source line per row and a current row. `ComalBackend::debugLayout()` and
   `Z80Backend::debugLayout()` give the empty tables, shown when the language changes; at a pause the
   backend fills them and `RunWorker::debugStateChanged` carries them to `DebugPanel::updateTables`. The
   panel builds its tabs from them; only Breakpoints, which comes from the editor, is fixed.
3. **One console path.** ✅ A backend has a `ConsoleMode`: `Lines` (COMAL) or `Keys` (Z80). All program output,
   clear-screen and input requests reach the GUI as `RunWorker::consoleOutput`, `consoleCleared`,
   `lineRequested` and `keyRequested`, and input goes back through `provideLine` or `provideKeys`. Output of
   both languages is batched. `ComalBackend` forwards its own `QtIO`; the persistent interpreter used for
   direct commands keeps its direct wiring in the main window, because it outlives a worker (a SPAWNed
   procedure can print after the command). The panel clears the screen with escape codes through the pty,
   so a clear stays in order with the text before it.
4. **UI contributions per backend.** ✅ `LanguageProfile` (`language_profile.h`) describes each language: its
   source and program extensions, whether it has a build step (Assemble and Rebuild, the Assembly Output
   dock), whether runs get the CP/M settings, and whether the Help panel follows keywords (and LSP hover).
   `detectLanguageFromFilePath()` and `needsBuild()` are the only extension checks; the main window and
   `RunWorker` ask them. COMAL runs and direct commands no longer get the CP/M settings
   (`MainWindow::applyLanguageSettings`). The Settings dialog has a page for fonts and colours and one for
   CP/M. Find and Find Next (F3), Quick Reference (F1, the Help panel for the current language) and About
   work; the disabled Recent Files, Editor Preferences and Key Bindings entries are gone. The CP/M Command
   Prompt stays in the Program menu for every language: it does not depend on the file being edited.
5. **Merge `onRun` and `startSingleStepRun`.** ✅ Both start a run with `MainWindow::startProgram(title,
   singleStep)`; they differ only in what they do when a program already runs (continue a paused one, or take
   one step). Assemble, the CP/M prompt and direct commands keep their own short setups, because each starts a
   different kind of run.

Cleanups folded in along the way (all done): delete the unused `IDebugAdapter`; keep one file-extension
check; make Assemble assemble without running (it writes `NAME.COM` next to the source); make the no-op
menu entries work or remove them.
