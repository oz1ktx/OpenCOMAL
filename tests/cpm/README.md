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

Run them with `build/libcomal-cpm/cpm-run` (`-t` traces BDOS calls). Programs marked ✅ have a `cpm_*` CTest.

| Program | Try it with | Status | Still missing |
|---|---|---|---|
| `DUMP.COM` | `-d tests/cpm DUMP.COM TEST.TXT` | ✅ works | — |
| `SUBMIT.COM` | `X` | ✅ reports the missing `.SUB` file | needs file writing (`$$$.SUB`) to do real work |
| `DDT.COM` | `DUMP.COM`, input `D100,10F` | ✅ loads, dumps, `G0` exits | `L` (disassemble), `A` and the rest are untested |
| `BBCBASIC.COM` | interactive | ✅ runs statements interactively | file commands (`SAVE`, `LOAD`, `*DIR`) need the functions below |
| `LOAD.COM` | `DUMP` (needs `DUMP.HEX` from ASM) | runs, but the input file can't exist yet | 22 make, 21 write, 19 delete |
| `ASM.COM` | `-d tests/cpm/cpm22 ASM.COM DUMP` (assembles `DUMP.ASM`) | stops at BDOS 19 | 19 delete, 22 make, 21 write; 14 select disk |
| `ED.COM` | `TEST.TXT` | stops at BDOS 14 | 14, 19, 22, 21, 23 rename |
| `PIP.COM` | `COPY.TXT=TEST.TXT` | stops at BDOS 32 | 32 user code, 14, 17/18 search, 19, 22, 21, 36 |
| `STAT.COM` | no tail, then `TEST.TXT` | stops at BDOS 24 / 31 | 24 login vector, 29 R/O vector, 31 DPB, 27 alloc vector, 17/18 |
| `ZEXDOC.COM` | `-m 0` (minutes) | all groups reached so far pass | nothing; it's just long |

None of these call the BIOS directly. There is no BIOS jump table yet (the word at `0001h` points to `0000h`), and commercial programs will need one.
