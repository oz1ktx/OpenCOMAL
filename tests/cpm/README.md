# Original CP/M-80 test binaries

Real CP/M programs used to find gaps in the `libcomal-cpm` Z80/BDOS emulation.
They are test fixtures and are not shipped with OpenCOMAL.

| Path | Origin | License |
|---|---|---|
| `cpm22/*.COM`, `cpm22/DUMP.ASM` | Digital Research CP/M 2.2 distribution disk (Xerox 1800 build), `cpm22-b.zip` from http://www.cpm.z80.de/ | DRDOS, Inc. (Bryan Sparks) July 2022 grant to "use, distribute, modify… CP/M and its derivatives". It replaced the 2001 Lineo grant, which was limited to that website. See http://www.cpm.z80.de/license.html |
| `bbcbasic/BBCBASIC.COM` | R.T. Russell, https://github.com/rtrussell/BBCZ80 (`bin/cpm`, built for RunCPM) | zlib, see `bbcbasic/licence.txt` |
| `zex/ZEXDOC.COM` | Frank Cringle's Z80 instruction exerciser, from https://github.com/anotherlin/z80emu `testfiles/` | GPL-2.0 |
| `TEST.TXT` | Small CR/LF text file, padded with `^Z`, used as input | — |

## Status

Run them with `build/libcomal-cpm/cpm-run` (`-t` traces BDOS and BIOS calls, with FCB contents). Each ✅ has a CTest:
`cpm_*` in `libcomal-cpm/CMakeLists.txt`. The ones that write files run through `run_scenario.sh` in a temporary folder.

| Program | Try it with | Status |
|---|---|---|
| `DUMP.COM` | `DUMP TEST.TXT` | ✅ hex dump; no argument reports the missing file |
| `SUBMIT.COM` | `SUBMIT X` | ✅ reports the missing `.SUB` file here; run from the command prompt, it runs the job (`cpm_ccp_submit`) |
| `DDT.COM` | `DDT DUMP.COM`, then `D100,10F`, `G0` | ✅ loads, dumps and exits |
| `ASM.COM` + `LOAD.COM` | `ASM HELLO`, `LOAD HELLO`, `HELLO` | ✅ assembles `HELLO.ASM` into `.HEX`/`.PRN`, loads it into `HELLO.COM`, which runs |
| `PIP.COM` | `PIP COPY.TXT=TEST.TXT`, `PIP B:=*.TXT` | ✅ copies, including wildcards and drive B: |
| `STAT.COM` | `STAT`, `STAT *.*`, `STAT DSK:` | ✅ free space, file list with sizes, drive characteristics |
| `ED.COM` | `ED EDIT.TXT` | ✅ edits; writes `EDIT.$$$`, keeps `EDIT.BAK` |
| `BBCBASIC.COM` | interactive | ✅ statements, `SAVE`/`LOAD`, `*DIR` |
| `ZEXDOC.COM` | `-m 0` (takes minutes) | every group reached so far passes |

Notes:
- `cpm22/DUMP.ASM` is damaged on the original distribution disk: part of its variable area was overwritten with
  `E5` filler bytes. ASM reports the undefined labels (`U`) exactly as real CP/M would. `HELLO.ASM` is a clean source for the ASM test.
- CP/M files are whole 128-byte records, so copies of `TEST.TXT` (26 bytes) come out as 128 bytes padded with `^Z`.
- Drives: A: is the drive folder. B: to P: are subfolders named `B` to `P` inside it, when they exist.
- None of these programs call the BIOS directly. The BIOS jump table is covered by `test_bios_jump_table` in
  `comal-ide/tests/test_z80_backend_bdos.cpp`. Microsoft BASIC-80 5.21 (not included: proprietary) has been checked by hand, and copies
  the console entries out of the table.
- Turbo Pascal 3.01A (not included: proprietary) has also been checked by hand in the IDE: editor, compile to memory and to `.COM`,
  and its MicroCalc demo. Install it with `TINST`: screen type 6 (ANSI), then under Command installation the arrow keys as `ESC [ A`
  to `ESC [ D`. Home is `ESC [ H`, End is `ESC [ F` and Backspace is `^H`. It stores at most three characters per key, so
  PgUp, PgDn, Ins and Del (four characters) cannot be installed; use `^R`, `^C`, `^V` and `^G`.
