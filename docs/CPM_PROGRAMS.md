# Running CP/M programs and Z80 assembly

OpenCOMAL runs CP/M-80 programs (`.COM` files) on an emulated Z80, with CP/M 2.2 system calls and a VT100 terminal.
You can also write your own programs in Z80 assembly. Both work in the IDE and from the command line.

Programs that have been tried include the CP/M 2.2 tools (PIP, STAT, ED, ASM, LOAD, DDT), BBC BASIC, Microsoft BASIC-80
and Turbo Pascal 3.01A. See [tests/cpm/README.md](../tests/cpm/README.md) for the details.

## In the IDE

1. Open the `.COM` file. The editor shows its contents as a hex dump.
2. Click **Run** in the toolbar, or press F5.
3. Type in the Console. While the program runs, the Console is its screen and keyboard, at least 80×24 characters.
4. Leave the program with its own quit command, or press Shift+F5 (**Stop**).

While the program runs and the Console has focus, Ctrl+letter goes to the program. Ctrl+S, for example, does not save your file.
Click in the editor to get the IDE shortcuts back.

You can change the font and colours under Settings, in the Output Panel group. `GreenOnBlack` looks like an old phosphor screen.

To give a program arguments, start it from the CP/M command prompt.

## The CP/M command prompt

Choose Program → CP/M Command Prompt in the IDE, or run `cpm-run` without a program name. This starts the original
Digital Research command processor (the CCP):

```
A>DIR
A: PIP      COM : STAT     COM : TEST     TXT
A>PIP COPY.TXT=TEST.TXT
A>TYPE COPY.TXT
```

When a program ends, you are back at the prompt.

| Command | What it does |
|---|---|
| `DIR`, `DIR *.TXT` | List files |
| `TYPE FILE.TXT` | Show a text file |
| `REN NEW.TXT=OLD.TXT` | Rename a file (the new name comes first) |
| `ERA FILE.TXT` | Delete a file |
| `SAVE 4 PROG.COM` | Save 4 pages (1K) of memory from `0100h` to a file |
| `B:` | Change to drive B: |
| `USER 1` | Change user number (all users see the same files) |
| `NAME arguments` | Run `NAME.COM` |
| `EXIT` | Leave the prompt. This one is an OpenCOMAL addition |

**`ERA` deletes the real files on your computer**, and there is no undo. `ERA *.*` asks first, but patterns such as `ERA *.TXT` do not.

Drive A: is chosen as described under [Files and drives](#files-and-drives). If the IDE has neither a drive setting nor an
open file, it asks for a folder.

Other commands are programs and must be on the drive. The original `PIP`, `STAT`, `ED`, `ASM`, `LOAD`, `DDT`, `DUMP` and `SUBMIT` are in
`tests/cpm/cpm22`. Copy them to your own folder to use them. `SUBMIT` runs a list of commands from a `.SUB` file.

## From the command line

```bash
build/libcomal-cpm/cpm-run                                # command prompt, A: is the current folder
build/libcomal-cpm/cpm-run PROGRAM.COM [ARGUMENTS...]     # one program
```

Arguments work as they do at the CP/M `A>` prompt:

```bash
build/libcomal-cpm/cpm-run -d tests/cpm tests/cpm/cpm22/DUMP.COM TEST.TXT
```

| Option | Meaning |
|---|---|
| `-d DIR` | Use `DIR` as drive A: (default: the program's folder, or the current folder for the prompt) |
| `-i TEXT` | Type `TEXT` instead of reading the keyboard; `\r` is Return, `\xHH` is any character |
| `-m N` | Stop after `N` instructions |
| `-t` | Log every BDOS and BIOS call |
| `-3` | Report CP/M 3.1 instead of 2.2, for programs that require CP/M 3 |

`cpm-run` exits with 0 when the program ends normally, 1 on an emulation error (such as an unsupported call), and 3 when
the program reports failure through the CP/M 3 return code (BDOS 108, `FF00h` to `FFFEh`).

With a single program, Ctrl+C and Ctrl+Z act on `cpm-run` itself, so start editors that use those keys from the prompt.
There they go to CP/M, and Ctrl+\ kills `cpm-run` if a program hangs.

## Files and drives

CP/M drives are ordinary folders on your computer:

- **A:** is the folder of the program or file you have open. To use another folder for all programs, set it in the IDE under
  Settings → Preferences → CP/M, or with `cpm-run -d`.
- **B:** to **P:** are subfolders of that folder named `B` to `P`, if they exist.

Good to know:

- File names must fit CP/M's 8+3 format, such as `LETTER.TXT`. Files with longer names are not visible to the program.
- Upper and lower case do not matter. New files get upper-case names.
- Programs change the real files in the folder, so keep a copy of anything you care about.
- CP/M text files use CR LF line endings. Convert Linux text files with `unix2dos` first.
- If a program cannot find its own files, check that the drive setting does not point to another folder.

## Setting up full-screen programs

Many CP/M programs come with an installer that asks which terminal you have. Choose **ANSI** or **VT100**.
If you see codes like `[2J` or `[0m` on the screen, or text in the wrong places, the program is set up for another terminal.

The special keys send these codes, if the installer asks for them:

| Key | Code | Key | Code |
|---|---|---|---|
| Up | `ESC [ A` | Home | `ESC [ H` |
| Down | `ESC [ B` | End | `ESC [ F` |
| Right | `ESC [ C` | PgUp / PgDn | `ESC [ 5 ~` / `ESC [ 6 ~` |
| Left | `ESC [ D` | Ins / Del | `ESC [ 2 ~` / `ESC [ 3 ~` |
| Backspace | Ctrl-H | Return | Ctrl-M |

### Example: Turbo Pascal 3.01A

Turbo Pascal is not included. Put `TURBO.COM`, `TURBO.MSG`, `TURBO.OVR` and the three `TINST` files in one folder, and keep a
copy, because `TINST` changes `TURBO.COM`.

1. Run `TINST.COM`.
2. Press `S` and choose terminal 6, ANSI. Answer `N` to modifying it, and press Return to keep the processor speed.
3. Press `C` to set up keys. Press the key itself at these entries, then Return. Press only Return at all the others.

   | Entry | Key |
   |---|---|
   | 1 Character left | Left |
   | 3 Character right | Right |
   | 6 Line up | Up |
   | 7 Line down | Down |
   | 12 To left on line | Home |
   | 13 To right on line | End |
   | 27 Delete left character | Backspace |

4. Press `Q`, then run `TURBO.COM`.

Do not install PgUp, PgDn, Ins or Del: Turbo Pascal keeps only three characters per key. Use its own keys instead:
^R and ^C for page up and down, ^V for insert mode, ^G to delete a character. ^K ^D leaves the editor.

## Writing your own programs

Open or create a `.asm`, `.z80` or `.s` file and click **Run**. It is assembled with `sjasmplus` to a `.COM` file in the
`.opencomal-build` folder next to the source, and then started.

```asm
        ORG 0100h           ; CP/M programs start here
        LD  DE,message
        LD  C,9             ; BDOS function 9: print text up to "$"
        CALL 5
        RET                 ; back to CP/M

message:
        DB  "Hello from the Z80",13,10,"$"
```

- Program → Assemble builds without running and writes `NAME.COM` next to the source, where the A> prompt finds it
  (a name longer than 8 characters must be shortened to run it there). Errors and the listing are shown in the assembly
  output panel.
- Program → Toggle Breakpoint (F9) marks a line. The program pauses there, and the Debug panel shows registers, flags, memory
  and disassembly. Step with F10 or F11, and continue with F5.
- `cpm-run` accepts source files too.

## Graphics (GSX)

CP/M programs written for GSX-80, Digital Research's Graphics System Extension, draw in the **Graphics** panel. The
panel opens when a program first draws. The IDE answers GSX calls (BDOS function 115) itself, as a 640×400 screen
with 16 colours:

- lines in 6 styles and any width, markers, text in any size and angle, and filled areas
  (hollow, solid, 6 grey patterns, 6 hatches)
- bars, arcs, pie slices and circles
- the palette (function 14) and the four write modes: replace, transparent, XOR and erase
- the text screen escapes (function 5: cursor movement and position, clearing, reverse video, text), which programs use
  for their menus. They appear in the console terminal, a 24×80 text screen
- the locator (pointer input): move the mouse over the Graphics panel and click (left or right button), or use the
  arrow keys in the console terminal and press any other key to select. A crosshair shows where the locator is.
  Clicking the picture does not take the keyboard from the console terminal, so you can click and then type
- the other input devices, all in the console terminal: a valuator (a number: arrow keys up and down change it by 1,
  Page Up and Page Down by 10, Return ends), a choice (keys 1 to 9, and 0 for choice 10) and strings (typed and
  ended with Return)
- cell arrays (pictures made of coloured cells), and reading them back

Not yet: devices other than the screen (plotters, printers). A program asking for those gets no answer, which GSX
programs take as "not supported".

GSX programs are usually shipped with a loader in front, added by Digital Research's GENGRAF, which loads `GSX.SYS` and
a device driver named in `ASSIGN.SYS`. You do not need those files: the loader is skipped and the program starts
directly.

To try it, run `tests/cpm/gsx/GSXTEST.COM` (John Elliott's GSX test program) and pick a test from its menu; its
`GSXTEST.TXT` says what each screen should look like. `cpm-run` has no graphics; `build/libcomal-gsx/gsx-render` runs a
GSX program without the IDE and saves its screen as a PNG (`-t` traces BDOS and GSX calls):

```bash
build/libcomal-gsx/gsx-render tests/cpm/gsx/GSXTEST.COM L1 lines.png    # keys L, 1: the first line test
```

Digital Research's DR Graph (1983) works too: copy its disk's files to a folder, run `GRAPH.COM` from there (some
archives of it name the file `GRAPH.CPM`: rename it to `GRAPH.COM`), and
choose `2` and `SAMPLE1` to recall a sample chart, then `9` to display it. Its menus are in the console and the chart
in the Graphics panel.

Digital Research's DR Draw needs CP/M 3 (tick "Report CP/M 3.1 instead of 2.2" in Settings → Preferences → CP/M) and the locator: run
`DRAW.COM` from a folder with its disk's files (rename `DRAW.CPM` to `DRAW.COM` if that is its name), point at a menu
item and click. Its PICK is the left button (or Space) and DONE the right button (or Return). `Recall` and
`SAMPLE1` show a sample picture.

## What works and what does not

| Area | Support |
|---|---|
| BDOS | All CP/M 2.2 functions, 0 to 40. An unknown call stops the program and reports its number |
| CP/M 3 BDOS | 44 multi-sector count, 45 error mode, 46 free space, 47 chain, 48 flush, 49 system control block, 50 direct BIOS call, 99 truncate, 102 file date stamps (the host file's modification time), 104/105 date and time (the host clock, which is never set), 108 return code, 109 console mode (only raw output has an effect), 110 `$` delimiter, 111/112 print and list block, 152 parse filename. BDOS 12 reports 2.2 unless you ask for 3.1: in the IDE tick "Report CP/M 3.1 instead of 2.2" in Settings → Preferences → CP/M, or use `cpm-run -3` |
| CP/M 3 programs | Digital Research's CP/M 3 utilities run when 3.1 is reported: DATE, DIR, SHOW, TYPE, SETDEF, HELP, PIP, ED, ERASE, RENAME, SID, and the ones that leave an RSX (resident system extension) in memory: GET, PUT, SAVE, SUBMIT and SET. The prompt is still the CP/M 2.2 CCP: type `A:DIR`, `A:TYPE` or `A:SAVE` for the CP/M 3 programs, because plain `DIR`, `TYPE` and `SAVE` are the CCP's own |
| BIOS | Console calls work. The printer and punch discard output, and the reader is always empty |
| CP/M 3 BIOS | Entries 17–32 are in the jump table. `MOVE` copies memory, the device and drive tables are empty, and the bank calls are accepted but there is only one 64K bank. A call past the table stops the program |
| Disk sectors | Reading and writing them directly returns an error, because drives are folders. Disk repair and format tools will not work |
| Disk images | Not supported. Extract the files to a folder first |
| `A>` prompt | The original CP/M 2.2 CCP, plus `EXIT` |
| User areas | All users see the same files |
| GSX graphics | BDOS 115 draws in the Graphics panel; see [Graphics (GSX)](#graphics-gsx) |
| Hardware ports | Not emulated, so programs written for one particular computer's hardware will not work |
| Speed | As fast as your computer allows. Games and delays may run too fast |

Memory: programs load at `0100h` and can use memory up to `F000h`, where the system starts. From the prompt, a program
file can be at most 57K, because the CCP is at `E800h` while it loads. The program may overwrite it afterwards. An RSX that stays in memory
(after GET, PUT, SAVE or SUBMIT) sits below `F000h`, and the CCP moves down below it, so programs then have less memory.

For how it works inside, see [libcomal-cpm/README.md](../libcomal-cpm/README.md).
