# comal-ide

Qt6 graphical IDE for writing, running, and debugging COMAL programs.

## Features

- **Multi-tab editor** with syntax highlighting (custom `QsciLexerComal` via QScintilla)
- **Run / Stop** — execute programs and interrupt them with a single button
- **Format Source** — COMAL auto-indentation/keyword capitalisation plus conservative Z80 assembly formatting
- **Live LSP diagnostics** — parse errors shown inline in the editor as you type (via embedded `comal-lsp`)
- **Graphics panel** — renders `DRAW` output from running programs
- **Direct command panel** — a console terminal with a `> ` prompt for direct commands (Up/Down recall earlier ones); a program's definitions are retained between commands
- **Console terminal** — the Direct command panel's output is a terminal (qtermwidget). While a Z80/CP/M program runs, the terminal itself is the keyboard: keys go straight to the program through `RunWorker` to `Z80Backend` (an `IConsoleInput`). COMAL `INPUT` and direct commands are typed in the terminal too, at the cursor, and can be edited (`TerminalLineEditor`)
- **File browser panel** — navigate and open `.lst` files
- **Debug panel** — breakpoints, step, variable inspection; Z80 register/memory/disassembly view for assembly programs
- **Assembly output panel** — assembles Z80 `.asm` source via `sjasmplus` and runs the resulting `.COM` file
- **CP/M drive mapping** — assembly/`.COM` programs can read and write through a user-selected host folder mapped as the active CP/M drive
- **Sound** — `TONE` and `PLAY` statements produce audio via `libcomal-sound`
- **Settings dialog** — editor/output fonts and persistent CP/M drive folder selection

## Architecture

| Component | Purpose |
|-----------|---------|
| `main_window.cpp` | Top-level window, menu bar, panel wiring |
| `code_editor_panel.cpp` | QScintilla-based editor with LSP annotation |
| `qsci_lexer_comal.cpp` | Custom QScintilla lexer for COMAL syntax |
| `run_worker.cpp` | Background thread that drives `libcomal-runtime` and `libcomal-cpm` |
| `graphics_panel.cpp` | `QGraphicsScene` renderer for `libcomal-graphics` output |
| `direct_command_panel.cpp` | Interactive command entry and output |
| `debug_panel.cpp` | Breakpoint and variable inspector |
| `assembly_output_panel.cpp` | Z80 assembly workflow panel |
| `comal_lsp_client.h/cpp` | Embedded LSP client talking to `comal-lsp` |

## Dependencies

- Qt 6 (Base, SVG)
- QScintilla2 for Qt6 (`libqscintilla2-qt6-dev`)
- `libcomal-parser`, `libcomal-runtime`, `libcomal-cpm`, `libcomal-graphics`, `libcomal-sound` (internal)

## Building

```bash
cd build && cmake .. && make comal-ide -j$(nproc)
```

## See Also

- [`comal-lsp`](../comal-lsp/README.md) — LSP server embedded in the IDE
- [`libcomal-runtime`](../libcomal-runtime/README.md) — execution engine
- [`docs/PROJECT_STATUS.md`](../docs/PROJECT_STATUS.md) — overall project status
