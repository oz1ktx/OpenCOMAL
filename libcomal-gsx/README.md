# libcomal-gsx: GSX-80 graphics for CP/M programs

GSX-80 was Digital Research's Graphics System Extension for CP/M. A program calls BDOS function 115 with DE pointing
to five array addresses (CONTRL, INTIN, PTSIN, INTOUT, PTSOUT); CONTRL[0] is the GSX function, 1–33. On a real
machine `GSX.SYS` (the GDOS) answered, with a device driver (the GIOS, `DD*.PRL`) chosen in `ASSIGN.SYS`.

Here the IDE answers instead, and this library does it. The CP/M emulation (`libcomal-cpm`) knows nothing about
graphics: it only offers `IBdosExtension`, a hook for BDOS functions it does not have, and this library plugs into it.

| Part | Role |
|---|---|
| `GsxEngine` | Decodes one call. Keeps the attributes (line, marker, text, fill, write mode) and the 16-colour palette, converts normalized coordinates (0–32767, origin bottom left) to device pixels, and turns markers, arcs, pies and circles into lines and polygons, as a GDOS and driver did between them. Writes the counts of returned values to CONTRL[2] and [4]. |
| `IGsxDevice` | What the engine draws on: lines, filled polygons, text, clear. Coordinates are pixels, colours RGB. |
| `GsxExtension` | The `IBdosExtension`: function 115 goes to the engine; `programStarting` skips GENGRAF's loader. |
| `skipGengrafLoader` | GENGRAF puts a loader in front of GSX programs that loads `GSX.SYS` and the driver from disk. It ends by moving the real program down to 0100h with a copy loop; the address of the program is read from that code (`LXI H,0480h` in GSXTEST). With GSX already present, the program is moved down before the loader runs. |
| `RecordingGsxDevice` | Lists the calls, for tests. |
| `RasterGsxDevice` (`comal-gsx-raster`, needs Qt GUI) | 640×400 `QImage`, drawn without antialiasing. Each primitive is drawn into two masks (its pixels, and its pattern's 1 bits), then combined with the screen by write mode: replace (1 bits in the colour, 0 bits in colour 0), transparent, XOR, erase (0 bits in colour 0). Thread-safe `frame()` and `takeChanged()` for the IDE. |
| `gsx-render` | Runs a GSX program headless with given keys and saves the screen as PNG. The run ends when the program waits for a key after the last one, or polls 100000 times; `-t` traces BDOS and GSX calls. |

## Choices

- **Workstation info** (Open Workstation's 45 INTOUT values) follows GEM's `v_opnwk` layout, as John Elliott's
  GSXTEST reads it. The device reports continuous text sizes, line widths and marker sizes, 6 line types, 5 marker
  types, 6 patterns, 6 hatches, 16 colours, 5 GDPs (bar, arc, pie, circle, text), colour, text rotation and fill, cell
  arrays, and one input device of each class (locator, valuator, choice, string).
- **Colour 0 to 7** start as black, red, green, blue, cyan, yellow, magenta, white, as GSX drivers did. The screen is
  true colour: changing a palette entry (function 14) affects what is drawn next, not what is on the screen.
- **Only device numbers 1–9** (screens) open. Others return nothing, so the program sees the open fail.
- **Hollow fills** draw the interior in colour 0 (in replace mode) and an outline in the fill colour; other fills
  have no outline, so XOR fills stay correct. Polygons are filled odd-even.
- **Text** uses the system's fixed-width font. Function 12's height is used as the character cell height (8 to 128
  pixels), as the programs tried with expect: DR Draw sizes its menu boxes from it.
- **Circles** (GDP 4) take the radius from the 4th point when there are 4, as GSX-80 programs send them (DR Draw,
  GSXTEST: centre, rim point twice, radius), and from the 3rd when there are 3 (GEM's `v_circle`).
- **Counts**: functions with a fixed number of inputs (the attribute setters, function 14, escapes) read them
  whatever CONTRL[3] says, because some programs leave it at 0 (DR Graph sets its palette that way). Only Open
  Workstation, text and polygons use the counts.
- **Text screen escapes** (function 5) write VT100 sequences to the console through `IBdosServices::consoleWrite`,
  for a 24×80 screen: cursor up/down/left/right, home, position (11) and where it is (15, tracked by the engine),
  clear to end of screen and line, text (12), reverse video. Entering and leaving graphics mode change nothing: the
  graphics have their own panel.
- **Locator** (function 28, mode set by 33): `IGsxPointer` is the mouse (in the IDE, over the Graphics panel); its
  buttons end a request with keys 32 (left) and 33 (right), as in GEM. Without a pointer, or as well, the arrow keys
  (VT100 or ^E ^X ^S ^D) move the locator 8 pixels and any other key ends the request and is returned. Sample mode
  returns at once and, as in GEM, gives a point only if the locator moved and a key only if one was pressed; a key
  that comes with a move waits for the next sample, because DR Draw ignores a key returned with a point. A request shows a crosshair at the locator (`IGsxDevice::setCursor`), as escapes 18 and 19 do;
  escape 16 says whether there is a pointer. Key input and stop requests come through `IBdosServices`.
- **Other input** comes from the console terminal; INTIN[0] is the device number, as for the locator. The
  valuator (29) starts at INTIN[1]; the arrow keys change it by 1, Page Up and Page Down by 10, and in request
  mode Return ends it. Choice (30): keys 1 to 9 are choices 1 to 9, and 0 is 10. String (31): a line of at most
  INTIN[1] characters, echoed in the terminal when INTIN[2] is 1 (not at the PTSIN echo position: the text screen
  is the terminal), with Backspace/Delete, ended by Return. In sample mode a key that is not for the device goes
  back to the program (`IBdosServices::consoleUnreadKey`), so a program polling the BDOS for ESC still sees it.
- **Cell arrays** (10): CONTRL[5] the row length, [6] the cells used per row, [7] the rows, [8] the write mode;
  colours row by row from the top. Colour 0 counts as background, as a pattern's 0 bits do: transparent mode skips
  those cells and erase mode paints only them. Inquire Cell Array (27) reads the colour at each cell's centre back
  through `IGsxDevice::pixel` and returns -1 (and sets the invalid flag in CONTRL[9]) when no palette entry has it.
- **Unsupported calls** (hard copy and the other printer and plotter escapes) return no values, which programs
  take as "not supported".

## Tried with

- John Elliott's GSXTEST (`tests/cpm/gsx`, the CTests). Its string request test hangs after the call returns,
  in GSXTEST's own code (a `DCX B` / `JNZ` loop: DCX sets no flags).
- Digital Research's DR Graph 1.0 (1983, not in the repository: its licence is unclear). Menus through the escapes,
  charts in lines, filled bars with patterns, and its own stroked lettering; it sets its palette with function 14.
- Digital Research's DR Draw 1.0 (not in the repository either). Needs CP/M 3 and the locator; menus are drawn in
  the graphics, and pictures recall and edit.

## Not yet

Other devices (plotter 11, printer 21, metafile 31), and more than one font.

## Tests

`test_gsx` (CTest `gsx`): the engine on a recording device, the GENGRAF skip on `tests/cpm/gsx/GSXTEST.COM`, and
GSXTEST run through `Z80CpmBackend` with keys, checking the background quadrants' pixels and that its line, text and
fill tests draw. These runs report CP/M 3.1: under 2.2 GSXTEST busy-waits for keys and the run would never end.
`test_z80_terminal_keyboard` runs GSXTEST in the IDE's worker and checks that the picture arrives.
