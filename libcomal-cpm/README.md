# libcomal-cpm

C++20 library for OpenCOMAL's Z80 assembly and CP/M-compatible execution path.

## Responsibilities

- **`.COM` image loading** — load binaries at `0100h` with CP/M-style warm-boot and BDOS vectors
- **Z80 execution** — run `.COM` programs on the vendored `redcode/Z80` core
- **BDOS** — CP/M 2.2 functions 0–40: console (with line editing), sequential and random file I/O, directory search, make/rename/delete, and disk information (DPB, allocation and login vectors). BDOS is trapped at its real entry address (`F000h`), so programs that redirect the `0005h` vector still work
- **BIOS** — the CP/M 2.2 jump table at `FA00h` (found through `0001h`): console I/O, `SELDSK` with disk parameters, dummy list/punch/reader devices. Raw sector access returns an error, since drives are host folders
- **Drives on host folders** — A: is the drive folder, and B:–P: are its subfolders `B`–`P` when present. File names are matched case-insensitively
- **Command prompt** — the original CP/M 2.2 CCP, see [`ccp/`](ccp/README.md)
- **CCP environment** — command tail at `0080h` and default FCBs at `005Ch`/`006Ch`, built from `RunRequest::commandTail`
- **Assembly integration** — assemble `.asm` / `.z80` / `.s` via the `sjasmplus` adapter
- **Source-level debug snapshots** — registers, flags, memory windows, and disassembly rows for paused execution

## Key Files

| File | Purpose |
|------|---------|
| `include/comal_cpm_backend.h` | Public backend, assembler, and debug snapshot interfaces |
| `include/z80_com_loader.h` | `.COM` image loader and memory layout |
| `src/comal_cpm_backend.cpp` | Z80 execution loop, BDOS shim, source mapping, assembler adapter |
| `src/z80_com_loader.cpp` | `.COM` loader implementation |
| `tools/cpm_run.cpp` | `cpm-run` command-line runner |

## Building

```bash
cd build && cmake .. && make comal-cpm -j$(nproc)
```

## cpm-run

Runs a `.COM` program (or a Z80 source file) in the terminal:

```bash
build/libcomal-cpm/cpm-run [options] [PROGRAM.COM [ARGUMENTS...]]    # no program: A> prompt
build/libcomal-cpm/cpm-run -d tests/cpm tests/cpm/cpm22/DUMP.COM TEST.TXT
build/libcomal-cpm/cpm-run tests/cpm/bbcbasic/BBCBASIC.COM          # interactive
build/libcomal-cpm/cpm-run -t -i 'PRINT 6*7\r*BYE\r' tests/cpm/bbcbasic/BBCBASIC.COM
```

- `ARGUMENTS` become the command tail, as typed after the program name at an `A>` prompt.
- `-d DIR` picks the host folder used as the drive (default: the program's folder).
- Console: a terminal is put in raw mode (key by key, no local echo; Ctrl-C still quits `cpm-run`).
  Piped input is read as it arrives. `-i TEXT` supplies input as a string and is "typed" only
  while the program sits idle at a prompt, because many programs poll the keyboard while printing
  and would otherwise swallow type-ahead.
- `-t` logs every BIOS and BDOS call to stderr. BDOS lines show the function, DE, caller address, result and, for file calls, the FCB (drive, name, position). Unsupported calls stop the run and are named.
- `-m N` sets an instruction limit (default: none).

The CTests `cpm_*` run the original CP/M binaries in [`tests/cpm`](../tests/cpm/README.md) through `cpm-run`.

## Design Choices

- **CPU core: redcode/Z80** (with Zeta), as git submodules. It is actively maintained, well tested and builds with CMake.
- **Assembler: `sjasmplus` behind the `IZ80Assembler` adapter.** It is maintained and BSD-licensed, but has many ZX Spectrum
  features. The adapter keeps those out of OpenCOMAL and lets the assembler be replaced.
- **Source is always assembled to a `.COM` file first**, then run through the same path as any other `.COM` file.
- **Drives are host folders, not disk images.** Files are easy to exchange with the host, at the cost of no sector access.

## See Also

- [Running CP/M programs and Z80 assembly](../docs/CPM_PROGRAMS.md) — user guide

- [`comal-ide`](../comal-ide/README.md) — Qt IDE that consumes this library for assembly workflows
- [`libcomal-runtime`](../libcomal-runtime/README.md) — COMAL runtime, kept separate from CP/M/Z80 handling
