# libcomal-cpm

C++20 library for OpenCOMAL's Z80 assembly and CP/M-compatible execution path.

## Responsibilities

- **`.COM` image loading** — load binaries at `0100h` with CP/M-style warm-boot and BDOS vectors
- **Z80 execution** — run `.COM` programs on the vendored `redcode/Z80` core
- **BDOS** — CP/M 2.2 functions 0–40: console (with line editing), sequential and random file I/O, directory search, make/rename/delete, and disk information (DPB, allocation and login vectors). BDOS is trapped at its real entry address (`F000h`), so programs that redirect the `0005h` vector still work
- **CP/M 3 BDOS** — 44–50, 99, 102, 104/105, 108–112 and 152. BDOS 12 reports 2.2 unless `RunRequest::cpmVersion` is `0x31` (`cpm-run -3`); Digital Research's CP/M 3 utilities then run (see [`tests/cpm`](../tests/cpm/README.md)).
- **RSXs** — CP/M 3 programs made with GENCOM start with a header page (first byte C9h) listing their RSXs. When the CPU first fetches 0100h, `loadRsxProgram()` does what Digital Research's LOADER does: each RSX is relocated below the module that 0005h leads to and linked in front of it, and the program is moved down to 0100h. At the prompt the chain survives warm boots, RSXs whose remove flag is set are dropped, and the CCP is loaded directly below the lowest RSX, because RSXs ignore calls from above them. To make GET, PUT, SUBMIT and SAVE work with the CP/M 2.2 CCP, the SCB's "CCP is running" flag is set while it runs, each program it starts first sends BDOS 59 (load) down the chain, the real BDOS address is kept at SCB page offset 98h, and BDOS 0 goes through the BIOS WBOOT entry when a program has hooked it
- **System control block** — 100 bytes at `F09Ch` (RSXs find fields by page offset, so it must start at offset 9Ch), laid out as in Digital Research's `RESBDOS.ASM`. Programs read it directly after asking BDOS 49 for its address (offset 3Ah), so it is real memory: the CP/M 3 settings (return code, console mode, delimiter, multi-sector count, error mode) are kept only there, and DMA, drive, user, column, clock and the search position are copied in after each BDOS and BIOS call. ERASE depends on the search fields. Chain (47) loads the CCP with the command in its buffer; without the prompt, the run ends when the CCP would prompt again. Multi-sector counts (44) apply to the sequential and random read/write calls
- **BIOS** — the jump table at `FA00h` (found through `0001h`): the 17 CP/M 2.2 entries and the 16 CP/M 3 ones. Console I/O, `SELDSK` with disk parameters, dummy list/punch/reader devices, CP/M 3 `MOVE`, empty device and drive tables. Raw sector access returns an error, since drives are host folders. The rest of the table, up to the traps at `FA80h`, also holds JPs, and calling one stops the run with "unsupported BIOS function n"
- **Bank switching (stubs)** — `SELMEM`, `SETBNK` and `XMOVE` record their bank numbers in `MemoryBanks`, but there is one 64K bank and `bankedByte()` maps every bank to it. That is the place to add banks to give a CP/M 3 program more memory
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
cd build && cmake .. && make comal-cpm -j2   # at most 2 jobs on an 8 GB machine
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
- `-3` makes BDOS 12 report CP/M 3.1, for programs that require it.
- `-t` logs every BIOS and BDOS call to stderr. BDOS lines show the function, DE, caller address, result and, for file calls, the FCB (drive, name, position). Unsupported calls stop the run and are named.
- `-m N` sets an instruction limit (default: none).
- Exit status: 0 normal end, 1 emulation error, 2 usage error, 3 when the program set a CP/M 3 failure return code (BDOS 108, `FF00h`–`FFFEh`).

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
