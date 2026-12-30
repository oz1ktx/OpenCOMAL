# OpenCOMAL — notes for Claude

A retro-computing nostalgia and experimentation project. It started as a modern C++20
rebuild of OpenCOMAL with a Qt6 IDE. **Current work: Z80 assembly and running
CP/M-80 `.COM` binaries** inside the same IDE.

Imported from `.github/copilot-instructions.md` (Copilot was used before Claude). That
file and `docs/PROJECT_STATUS.md` predate the Z80/CP/M work; this file is the more current one.

## Build, run, test

```bash
git submodule update --init --recursive        # third_party/Z80, Zeta, sjasmplus
cd build && cmake .. && make -j2                  # at most 2 jobs: 8 GB RAM, more can trigger the OOM killer
./build/libcomal-runtime/comal-run path/to/file.lst   # batch COMAL runner
./build/comal-ide/comal-ide                           # Qt6 IDE
./build/libcomal-cpm/cpm-run [-t] [PROG.COM [ARGS]]   # run a CP/M binary, or the A> prompt without one (-t: trace)
cd build && ctest --output-on-failure                 # all tests
bash tests/run_tests.sh                               # COMAL program tests only
```

- C++20, GCC 15, CMake ≥ 3.16. Fedora host (packages are `-devel`).
- Dependencies: Qt6 (base, svg), QScintilla-qt6, qtermwidget6, fluidsynth,
  ncurses, readline.
- Bison/Flex output (`parser.tab.cc`, `lex.yy.cc`) is generated into `build/libcomal-parser/`.
- `legacy/` is the original C implementation (`pdc*` files), for reference only. It has its own Makefile.
  `.github/CONTINUE_LATER.md` describes old socket work on the legacy tree, not the modern code.

## Layout

| Module | Role |
|---|---|
| `libcomal-parser/` | Bison/Flex grammar (`src/pdcpars.y`, `src/pdclex.l`) → modern AST (`include/comal_ast_modern.h`). Accepts numbered and numberless programs. |
| `libcomal-runtime/` | COMAL interpreter: `executor.cpp` (statement dispatch), `evaluator.cpp`, `builtins.cpp`, `value.cpp`, `scope.cpp`. Has no Z80/CP/M code. |
| `libcomal-cpm/` | Z80 + CP/M backend: `.COM` loader, Z80 run loop on `redcode/Z80`, BDOS shim, `sjasmplus` assembler adapter, debug snapshots. No graphics. |
| `libcomal-gsx/` | GSX-80 graphics (BDOS 115) as an `IBdosExtension` of libcomal-cpm: `GsxEngine` (attributes, coordinates, shapes), `IGsxDevice`, GENGRAF loader skip; `comal-gsx-raster` draws into a QImage (IDE Graphics panel); `gsx-render` tool. See its README. |
| `libcomal-graphics/` | 13 DRAW commands, scene model. |
| `libcomal-sound/` | TONE and PLAY: one `Player` per process, FluidSynth for tunes (ABC notation subset) and its audio output, TONE samples mixed in by `Player::render()`. See its README. `COMAL_FLUID_AUDIO_DRIVER=none` plays silently in real time (tests). |
| `comal-lsp/` | LSP server for COMAL. |
| `comal-ide/` | Qt6 IDE: `main_window.cpp`, `code_editor_panel.cpp`, `run_worker.cpp` (runs a backend on a thread, forwards Stop/Break/Continue to it), `language_backend.h` (`ILanguageBackend`, `IBackendHost`) with `comal_backend.cpp` and `z80_backend.cpp` (each owns its execution control; plan in `docs/IDE_BACKENDS.md`), `language_profile.h` (per-language extensions and UI: build step, CP/M settings, keyword help; the only extension check), `assembly_output_panel.cpp`, `direct_command_panel.cpp` (console, uses qtermwidget). |
| `third_party/` | Git submodules: `Z80`, `Zeta`, `sjasmplus`. Do not edit them. |
| `tests/` | `programs/` (numbered `.lst`), `programs-nonum/`, `assembly/` (`.asm` + `demo.com`), `cpm/` (original CP/M binaries), `run_tests.sh`. |

## Z80 / CP/M-80 path (current focus)

- User guide: `docs/CPM_PROGRAMS.md` (keep it current when behavior changes). Design choices: `libcomal-cpm/README.md`.
- Flow: `.asm`/`.z80`/`.s` → `SjasmplusAssembler` (behind `IZ80Assembler`) → `.COM` → `Z80CpmBackend`.
  Raw `.com` files take the same execution path.
- CP/M memory layout: program loaded at `0100h`, warm boot at `0000h`, `0005h` holds `JP F000h`,
  and BDOS is trapped when the CPU fetches `F000h` (so programs like DDT can redirect `0005h`).
  The command tail is at `0080h` (also the default DMA), and the default FCBs are at `005Ch`/`006Ch` (`RunRequest::commandTail`).
- BDOS: all CP/M 2.2 functions 0–40 are implemented, plus 248 (RunCPM ms timer) and the CP/M 3 functions 44–50, 59/60, 99–102,
  104/105, 108–112 and 152. BDOS 12 reports 2.2, or 3.1 with `RunRequest::cpmVersion = 0x31` (`cpm-run -3`, IDE setting `CpmDrive/ReportCpm3`); DRI's CP/M 3 utilities in
  `tests/cpm/cpm3/` then run. The CP/M 3 SCB is real memory at `F09Ch` (page offset 9Ch, which RSXs rely on) (programs read it directly): the CP/M 3 settings live only there, and
  `syncScb()` copies DMA/drive/user/column/clock in after each call. Results follow CP/M 2.2: A=L, B=H (multi-sector errors put the record
  count in H). An unsupported call stops the run with its number. Chain (47) refills the CCP's command buffer (`enterCommandPrompt(command)`);
  without the prompt, `chainOnly` ends the run when the CCP would ask for the next command.
- RSXs: a program whose first byte is C9h (CP/M 3 header) has its RSXs loaded by `loadRsxProgram()` when the CPU first fetches 0100h,
  whether `cpm-run` or the CCP loaded it: relocated below the module 0005h leads to and linked in front of the BDOS (F000h ends the chain).
  At the prompt, `enterCommandPrompt()` keeps the chain, removes RSXs whose remove flag is set, and loads the CCP directly below the lowest RSX,
  because RSXs ignore calls from above them. The CCP's "resident" SCB flag is set while it runs; each program the CCP starts first sends BDOS 59
  down the chain (SAVE acts on it). A warm boot does not rewrite the BIOS jump table (RSXs patch it), and BDOS 0 goes through a hooked WBOOT entry.
  Real BDOS address at SCB page offset 98h. The Y2K build's GET.COM carried the SUBMIT RSX, so `tests/cpm/cpm3/GET.COM` is from the original 3.0 disk.
- BIOS: the jump table is at `FA00h` (17 CP/M 2.2 entries + 16 CP/M 3 entries), and `0001h` points to its WBOOT entry (`FA03h`). Each entry is a real
  `JP` to its own trap address (`FA80h`+n), because some programs (MBASIC) copy the targets. Console calls work, list/punch/reader
  are dummies, and sector READ/WRITE return an error. Slots 33–41 trap too and stop with "unsupported BIOS function". The DPH is at `FAC0h`,
  after the traps. Bank switching is stubbed (`MemoryBanks`, `bankedByte()`): one 64K bank. `0000h` is not trapped, so programs can install their own warm boot handler.
- Command prompt: `RunRequest::commandPrompt` runs Digital Research's CCP (`libcomal-cpm/ccp/`, embedded by CMake) at `E800h`, or lower
  when RSXs are loaded: `CCP-E700.BIN` is the same code assembled one page lower, and the bytes that differ are relocated. Warm boots
  and BDOS 0 then reload it through `enterCommandPrompt()` instead of ending the run; `EXIT` ends it. A failed drive select from the CCP must
  warm boot, or `ERA C:*.*` would erase the current drive. `CCP.BIN` and `CCP-E700.BIN` are built from `CCP.ASM` by `build_ccp.sh`; `cpm_ccp_rebuild` checks they match.
- Files: drive A: is the host drive folder, and B:–P: are subfolders named `B`–`P` when present. Every FCB call
  works on the host file named in the FCB, at the record given by the FCB's own s2/ex/cr (or r0–r2). No per-FCB
  state is kept. Names are matched case-insensitively, and new files are created upper-case. Search
  (17/18) returns one directory entry per 16K extent. The DPB (2K blocks, 8 MB, 1024 entries) and the allocation vector
  are kept at `F010h`/`F100h`, above the BDOS entry. The `cpm_*` CTests and `tests/cpm/README.md` show what runs.
- Console input is `IConsoleInput` (`keyAvailable()` non-blocking, `readKey()` blocking, `nullopt` ends
  the run). In the IDE, `Z80Backend` implements it with a key queue filled from the console terminal
  (`DirectCommandPanel::programKeys`, from QTermWidget's `sendData` in teletype mode, so there is no local echo; BDOS echoes).
  The old `consoleInput` string and `consoleInputProvider` are adapted to it for tests and headless callers.
- The console terminal (qtermwidget) interprets VT100/ANSI codes. While a Z80 program runs it is at least 80x24, a bare LF is not
  turned into CR LF, and Ctrl+letter goes to the program instead of the menu shortcuts. `DirectCommandPanel` must never block when
  writing to the pty: the widget reads it on the same (GUI) thread. `RunWorker` batches all program output (`consoleOutput`, connect it queued) and waits when the GUI falls behind.
  A backend's `ConsoleMode` (`Lines` for COMAL, `Keys` for Z80) decides whether the terminal edits lines or is the program's keyboard.
  Clearing the terminal goes through the pty as escape codes (`ESC[H ESC[2J ESC[3J`), never `QTermWidget::clear()`, so it stays in order with the text.
- `comal-ide` must be built position-independent (`CMAKE_POSITION_INDEPENDENT_CODE`). Without it, pointer-to-member
  `connect()` to qtermwidget signals fails silently. `test_z80_terminal_keyboard` (offscreen, QTest) covers this.
- Files: FCB/DMA operations on the host filesystem. The drive defaults to the program's
  directory and can be remapped in IDE settings. There is no disk-image emulation.
- Console output goes to the same Direct Command panel as COMAL `PRINT`. IDE input is wired to Z80 console reads.
- COMAL `INPUT` is typed in the same terminal: `QtIO::readLine()` → `DirectCommandPanel::requestLine()` → `TerminalLineEditor`, which asks the terminal
  for the cursor position (`ESC[6n`) and edits from there. Direct commands are typed in the terminal too, at a `> ` prompt that
  `DirectCommandPanel::showPrompt()` shows whenever nothing runs (same line editor, with Up/Down history); there is no separate command box.
  Output that arrives at the prompt is written where the prompt was, and the prompt follows it.
  Stop ends the wait with `QtIO::cancelInput()` (throws `EscapeSignal`); Break waits for the answer. Test: `comal_terminal_input`.
- qtermwidget forces full font hinting, which can make bold wider than normal text, so the cursor drifts off bold lines.
  `DirectCommandPanel::setTerminalFont` corrects this; do not call `QTermWidget::setTerminalFont` directly.
- Menu and toolbar must share one `QAction` per shortcut. Two actions with the same key make it ambiguous, and Qt triggers neither.
- Debugging: source-level stepping, line breakpoints, and register/flag/memory/disassembly views when paused. The debug panel's tabs
  are the backend's `DebugTable`s (`debug_state.h`), plus Breakpoints; a new view is a new table in the backend, not a new tab in the panel.
- Tests: `comal-ide/tests/test_z80_com_loader.cpp` and `test_z80_backend_bdos.cpp` (CTest
  names `z80_com_loader` and `z80_backend_bdos`). Check runtime output through `z80RuntimeOutput`, not `errorMessage`.
  The `cpm_*` CTests run original CP/M binaries from `tests/cpm/` through `cpm-run` and match on their output.
- GSX: libcomal-cpm only has the generic `IBdosExtension` hook (`RunRequest::bdosExtensions`: extra BDOS functions, given `IBdosServices`
  (memory, console output and key input, `consoleUnreadKey` to give a key back, `stopRequested`), and `programStarting` when a program is about to run at 0100h). All graphics code is in `libcomal-gsx`. `Z80Backend` owns a `RasterGsxDevice`; `RunWorker` polls it
  (`ILanguageBackend::takeGraphicsFrame`) on its output timer and emits `graphicsFrame`, shown by `GraphicsPanel::showFrame`.
  The mouse over the frame (`GraphicsPanel::pointerChanged` → `RunWorker::providePointer`) is the GSX locator: `Z80Backend` is the
  `IGsxPointer` in the IDE only; headless runs move the locator with keys.
  Test: `gsx` (engine, GENGRAF, GSXTEST pixels). Headless GSXTEST runs use CP/M 3, because under 2.2 it busy-waits for keys.
- Keep `sjasmplus` behind the adapter. Its ZX Spectrum features should not leak into OpenCOMAL.

## Conventions

- Make small, localized changes. Modern C++ files use the `comal_*` prefix; legacy C uses `pdc*`.
- Runtime `Value` is a `std::variant<int64_t, double, std::string>`. Control flow uses exceptions
  (`ReturnSignal`, `StopSignal`). Scopes use `ScopeStack` (with CLOSED support).
- New COMAL statements go into the executor dispatch switch, with a test `.lst` added under `tests/`.
- New Z80/BDOS behavior needs a test case in `test_z80_backend_bdos.cpp`.
- Keyword help lives in `docs/comal-keyword-docs.tsv`. A CTest checks its format.
- Tests that are interactive or loop forever are skipped in `tests/run_tests.sh`. Add new ones of that kind to its skip list.
