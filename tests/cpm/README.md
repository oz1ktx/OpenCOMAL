# Original CP/M-80 test binaries

Real CP/M programs used to find gaps in the `libcomal-cpm` Z80/BDOS emulation.
They are test fixtures and are not shipped with OpenCOMAL.

| Path | Origin | License |
|---|---|---|
| `cpm22/*.COM`, `cpm22/DUMP.ASM` | Digital Research CP/M 2.2 distribution disk (Xerox 1800 build), `cpm22-b.zip` from http://www.cpm.z80.de/ | DRDOS, Inc. (Bryan Sparks) July 2022 grant to "use, distribute, modify… CP/M and its derivatives". It replaced the 2001 Lineo grant, which was limited to that website. See http://www.cpm.z80.de/license.html |
| `cpm3/*.COM`, `cpm3/HELP.HLP`, `cpm3/README.ORIG` | Digital Research CP/M 3 utilities with John Elliott's year-2000 fixes, `cpm3bin_unix.zip` from http://www.cpm.z80.de/ (its README is kept as `README.ORIG`). Except `GET.COM`, which is from the original CP/M 3.0 disk, `cpm3-b.zip` from the same site: the Y2K build's `GET.COM` carries the SUBMIT RSX, so it ran its input file as commands and deleted it | Same DRDOS, Inc. July 2022 grant as `cpm22/` |
| `bbcbasic/BBCBASIC.COM` | R.T. Russell, https://github.com/rtrussell/BBCZ80 (`bin/cpm`, built for RunCPM) | zlib, see `bbcbasic/licence.txt` |
| `zex/ZEXDOC.COM` | Frank Cringle's Z80 instruction exerciser, from https://github.com/anotherlin/z80emu `testfiles/` | GPL-2.0 |
| `gsx/GSXTEST.COM`, `gsx/GSXTEST.TXT` | John Elliott's GSX driver test (v2.0, 2025), `gsxtest.zip` from https://www.seasip.info/Cpm/software/gsx80.html. Its 8080 source is in the zip | zlib, see `gsx/COPYING` |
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

CP/M 3 utilities (`cpm3/`) need `cpm-run -3`, which makes BDOS 12 report 3.1. Without it they print "Requires CP/M 3" (`cpm3_needs_version`).
Tested by the `cpm3_utilities` and `cpm3_files` scenarios.

| Program | Try it with | Status |
|---|---|---|
| `DATE.COM` | `DATE` | ✅ shows the host's date and time, in the format set with SETDEF |
| `DIR.COM` | `DIR [FULL]` | ✅ sorted listing with sizes and attributes |
| `SHOW.COM` | `SHOW`, `SHOW [DRIVES]`, `SHOW [USERS]` | ✅ free space, drive characteristics, users |
| `TYPE.COM` | `TYPE TEST.TXT` | ✅ shows the file, with page mode |
| `SETDEF.COM` | `SETDEF`, `SETDEF [UK]` | ✅ shows and changes the SCB settings |
| `HELP.COM` | `HELP DATE` | ✅ reads `HELP.HLP` |
| `PIP.COM`, `RENAME.COM`, `ERASE.COM` | `PIP COPY.TXT=TEST.TXT`, `RENAME NEW.TXT=COPY.TXT`, `ERASE NEW*.TXT` | ✅ |
| `ED.COM` | `ED TEST.TXT` | ✅ edits; uses BDOS 102 for the file's date stamps |
| `SID.COM` | `SID`, then `D100`, `G0` | ✅ by hand |
| `DEVICE.COM` | `DEVICE` | ✅ shows no physical devices (the BIOS has an empty device table) |
| `SUBMIT.COM` | `SUBMIT JOB` at the prompt | ✅ its RSX feeds the job's lines to the CCP |
| `PUT.COM` | `PUT CONSOLE OUTPUT TO FILE OUT.TXT` | ✅ later output also goes to the file |
| `GET.COM` | `GET CONSOLE INPUT FROM FILE CMDS.TXT`, then a program | ✅ the program reads its input from the file |
| `SAVE.COM` | `A:SAVE`, then a program | ✅ when the program ends, asks for a file name and an address range and saves that memory |
| `SET.COM` | `SET TEST.TXT [RO]` | ✅ (attributes are not kept on the host). Directory labels report a disk I/O error: there is no directory to keep one in |

GET, PUT, SAVE, SUBMIT and SET carry an RSX (resident system extension) behind a CP/M 3 header; see `libcomal-cpm/README.md`.
Tested by the `cpm3_rsx` scenario.

| Program | Try it with | Status |
|---|---|---|
| `GENCPM.COM`, `COPYSYS.COM`, `GENCOM.COM`, `HEXCOM.COM`, `PATCH.COM`, `DUMP.COM`, `CCP.COM` | | not tried: system building tools, or the CP/M 3 CCP |

Notes:
- `cpm22/DUMP.ASM` is damaged on the original distribution disk: part of its variable area was overwritten with
  `E5` filler bytes. ASM reports the undefined labels (`U`) exactly as real CP/M would. `HELLO.ASM` is a clean source for the ASM test.
- CP/M files are whole 128-byte records, so copies of `TEST.TXT` (26 bytes) come out as 128 bytes padded with `^Z`.
- At the CP/M 2.2 prompt, `DIR`, `TYPE`, `ERA`, `REN`, `SAVE` and `USER` are the CCP's own commands. Type `A:DIR`, `A:TYPE` or `A:SAVE`
  to run the CP/M 3 programs of that name instead.
- Drives: A: is the drive folder. B: to P: are subfolders named `B` to `P` inside it, when they exist.
- None of these programs call the BIOS directly. The BIOS jump table is covered by `test_bios_jump_table` in
  `comal-ide/tests/test_z80_backend_bdos.cpp`. Microsoft BASIC-80 5.21 (not included: proprietary) has been checked by hand, and copies
  the console entries out of the table.
- Turbo Pascal 3.01A (not included: proprietary) has also been checked by hand in the IDE: editor, compile to memory and to `.COM`,
  and its MicroCalc demo. Install it with `TINST`: screen type 6 (ANSI), then under Command installation the arrow keys as `ESC [ A`
  to `ESC [ D`. Home is `ESC [ H`, End is `ESC [ F` and Backspace is `^H`. It stores at most three characters per key, so
  PgUp, PgDn, Ins and Del (four characters) cannot be installed; use `^R`, `^C`, `^V` and `^G`.
