# PRISM on Windows

A native Win32 build of PRISM: one `prism.exe`, no Python, no Cygwin, no MSYS
runtime, no DLLs beyond the C runtime (none at all if you link statically).
It is 7,500 lines of C99: about 240 lines of Win32 console backend in `term.c`
plus 110 in `win_key.c` that are Windows-*facing* but portable, so the other
7,150 lines are the same code that runs on Linux and Android.

```
prism.exe            open the terminal UI on the built-in demo
prism.exe ui FILE    open the terminal UI on a program
prism.exe run FILE   optimise and render to PNG, print the pass log
prism.exe check FILE parse only
prism.exe passes     list the optimisation passes
prism.exe version    print the version, platform and build date
prism.exe update     install the newest release from GitHub
```

`prism.exe version` tells you whether a newer release exists; `prism.exe update`
installs it (static build, no installer, old binary kept as `prism.exe.old`).
The UI shows a `↑ x.y.z` badge in its status bar when one is available and `U`
installs it. See `../docs/UPDATING.md`.

## Build

Any one of these produces `native\prism.exe`.

| you have | command |
|---|---|
| Visual Studio 2019/2022 | open **x64 Native Tools Command Prompt**, `cd native`, run `build.bat` |
| PowerShell + any of the above | `cd native; .\build.ps1` (add `-Static`) |
| MSYS2 / w64devkit / mingw-w64 | `cd native`, run `build.bat gcc` (or `build.bat clang`) |
| mingw-w64 on Linux/macOS | `make windows` in `native/` (cross-compiles) |
| gcc/clang without a build system | `gcc -std=c99 -O2 -Wall -Wextra -static -o prism.exe *.c -lm` |
| any of the above | `build.bat check` — parses every example, runs the pass-number checks, dumps a UI frame |

The sources are:

```
app.c main.c util.c lexer.c parser.c mesh.c optimize.c render.c
png.c deflate.c runtime.c term.c win_key.c color.c sha256.c update.c tui.c
```

`build.bat` picks MSVC if `cl` is on `PATH`, else `gcc`, else `clang`, and tells
you what to do if it finds none. `build.bat clean` removes the binary.

Two entries in that list are easy to leave out and both have been: `deflate.c`
(the PNG compressor — without it the link fails on `deflate_all`) and
`win_key.c` (the key mapping, next section). `build.bat`, `build.ps1` and the
Makefile now all carry the same list, and `build.bat check` exists so a Windows
build can prove itself without Python or a shell.

All source files are pure ASCII (non-ASCII glyphs are `\xNN` escapes), so the
build does not depend on the source file encoding. MSVC still gets `/utf-8` for
good measure.

## What the terminal needs

* **Windows 10 1809 or newer**, Windows 11 preferred. **Windows Terminal is
  strongly recommended** — it renders the 24-bit colour, box drawing, block
  glyphs and mouse reporting that the UI is designed around.
* Virtual terminal processing. The program turns it on with
  `SetConsoleMode(ENABLE_VIRTUAL_TERMINAL_PROCESSING)`, keeps the answer, and
  `term_vt()` reports it. If the console refuses (conhost before Windows 10
  1511, or a wrapper that strips the flag) `prism ui` now says so and exits:

  ```
  prism: this console does not support VT escape sequences.
         Use Windows Terminal, or Windows 10 1511 or newer.
         Everything except `prism ui` still works.
  ```

  It used to keep going with colour off, which painted cursor-addressing escapes
  across the screen — worse than an honest refusal. `prism run`, `prism check`
  and `--dump` are unaffected.
* A font with box drawing and block elements. Consolas and Cascadia Mono both
  have them. If yours does not, set `PRISM_ASCII=1` before starting and the UI
  switches to `+ - | #` glyphs and one-pixel-per-cell images.
* The UI takes over the alternate screen and restores your scrollback on exit,
  the way `vim` or `less` do.

`Ctrl-C` does **not** kill the process: `ENABLE_PROCESSED_INPUT` is cleared, so
it arrives as an ordinary key event and the UI restores the screen and exits
cleanly. Belt and braces, a `SetConsoleCtrlHandler` is installed: `Ctrl-C` and
`Ctrl-Break` map to a clean shutdown (and then swallow the event),
`Ctrl-Close`, logoff and shutdown restore the console before Windows ends the
process, so nobody is left in an alternate screen with no cursor.

Output that is not a console (a pipe, a redirect, `> log.txt`) is written as
UTF-8 bytes with `WriteFile` instead of `WriteConsoleW`, and the console code
page is set to UTF-8 — otherwise a redirected run produced nothing at all.

## How the console layer works

There are two backends behind one small interface in `term.c`
(`term_init`, `term_write`, `term_poll_key`, `term_width`, `term_height`):

* **Win32** — `GetStdHandle`, `SetConsoleMode` for VT output, raw input and
  window/mouse events, `ReadConsoleInputW` to receive `KEY_EVENT`,
  `WINDOW_BUFFER_SIZE_EVENT` and `MOUSE_EVENT` records, and `WriteConsoleW`
  after converting the TUI's UTF-8 stream to UTF-16. Nothing polls; the console
  hands over whatever happened, including resizes.
* **POSIX** — `termios` raw mode, non-blocking `poll()` on stdin, ANSI escape
  parsing for keys and SGR mouse reports, `TIOCGWINSZ` for the size,
  `SIGWINCH`-free resize detection by comparing sizes each frame.

`tui.c` never sees any of that. It draws into an off-screen grid of cells
(character + foreground + background + attributes), diffs that grid against the
previous frame, and writes only the cells that changed as cursor-position plus
SGR runs. That is why resizing is instant, frames do not flicker, and a
completely unchanged screen produces zero output.

Colour depth is negotiated from `COLORTERM` / `TERM` / `NO_COLOR` and degrades
from 24-bit to xterm-256 to the 16 ANSI colours to plain text.

## The key mapping is portable C, and it is tested

A console gives you `KEY_EVENT_RECORD`s: a virtual key code, **one** UTF-16 code
unit, and a modifier mask. That mapping used to live inside `term.c`'s
`#ifdef _WIN32` half, which meant no machine without a Windows SDK could compile
it and nothing could test it — a bad home for the code that decides whether
Ctrl-C quits, whether AltGr types a character, and whether a pasted emoji
survives.

It now lives in **`win_key.c`**, which includes no Windows headers at all: it
takes a plain `RawKey` (`vk`, `ch`, `ctrl`, `alt`, `shift`) and returns a `Key`.
`term.c`'s Windows branch is a 10-line adapter, and `native/test/test_win_keys.c`
drives the mapping directly on any host — **44 checks**, part of `make check`:

```
win32 key mapping    ok (44 checks, 0 failed)
```

What those checks pin down, all of them things that were wrong or missing:

| behaviour | why it matters |
|---|---|
| AltGr (Windows reports it as `Ctrl+Alt`) types a character instead of firing a command | on a German/Polish/Turkish layout `@ { } [ ]` are AltGr chords; the old code read them as `Ctrl+<letter>` |
| high/low **surrogate pairs** are joined, lone surrogates dropped | pasting an emoji used to emit two invalid codepoints into the editor |
| a dead key or a modifier-only event produces nothing | accent keys on international layouts are a key-down with a zero code unit |
| `Ctrl-C`/`Ctrl-D`… become `KEY_CTRL_C` + the letter, exactly as the POSIX byte parser does | one behaviour, two backends |
| `Shift+Tab` is `KEY_BTAB`, `F1`–`F10` are contiguous, `F11`/`F12` unbound | matches the key table below |
| drag (`MOUSE_MOVED` with the button held) is a press, release is released | drag-to-orbit in the render pane did **not** work on Windows: only presses were forwarded |

The last one is a mouse fix rather than a key fix, and it is in `term.c`
(`MOUSE_MOVED` with `FROM_LEFT_1ST_BUTTON_PRESSED` now maps to a press, and the
button coming up maps to a release in the same encoding SGR mouse uses), so it is
covered by the type-check rather than the unit test.

## Keys

| key | action |
|---|---|
| `1`..`6` | Editor, Render, Mesh, Passes, Stats, Help |
| `tab` / `shift-tab` | next / previous view |
| `space` | play or pause the pass replay |
| `←` `→` | step one pass back / forward |
| `g` / `G` | jump to the first / last pass |
| `j` `k` | move within the current list |
| `d` | diff view: the mesh before and after the selected pass |
| `e` | edit the line under the caret in place; `enter` re-parses and re-runs |
| `x` | editor panes: auto, code only, code + render |
| `r` | re-run the whole program |
| `v` `w` `a` `u` | render view mode, wireframe, supersampling, block mode |
| `+` `-` | zoom |
| `←↑↓→` / drag / wheel | orbit / zoom the render |
| `o` | auto-orbit the render |
| `s` | save the selected mesh as `.obj` |
| `c` | save the current preview as `prism_preview.png` |
| `:` | command line (`:run`, `:open`, `:save`, `:lod`, `:view`, `:quit`, or any PRISM statement) |
| `q` / `ctrl-c` | quit |

Clicking a tab in the tab bar switches views; clicking a row in the pass list or
the mesh list selects it; dragging in the render pane orbits it.

## What is different from the Python version

The language, the twelve passes and the renderer are the same code paths
ported to C; `native/check.sh` asserts the numbers the documentation quotes
(90v/176t for the repaired gem, 276 triangles for `lod03`, volume 4.047 …) and
the rendered PNGs match the Python output to a mean absolute difference of
0.8/255.

The differences are these:

* **Speed.** `04_cleanup` runs in 0.22 s instead of 1.2 s, `02_lods` in 0.12 s
  instead of 18 s.
* **The TUI**, which the Python version never had.
* **PNG without zlib.** `deflate.c` is PRISM's own compressor — fixed-Huffman
  DEFLATE with a hash-chain LZ77 matcher, in an adler32 zlib wrapper — so there
  is still no library to link, but the files are now 15× smaller than stored
  blocks (a 640×360 render is ~69 kB instead of ~1 MB). Every render is checked
  by `tools/verify_png.py`, which inflates it with the reference zlib decoder and
  compares chunk CRCs, so "our own compressor" is not a claim taken on trust.
  The Win32 build also knows how to write BMP (`bmp_write`) for a
  zero-dependency screenshot.
* **The Unity build.** `make prism_unity` concatenates every source into
  `prism_all.c` if you would rather hand one file to a compiler.

## Build status, honestly

The shared core (lexer, parser, mesh optimiser, rasteriser, DEFLATE/PNG writer,
runtime, and all of the TUI drawing code) is compiled, run and tested here — the
Linux build is the same sources minus the `#ifdef _WIN32` blocks. `native/check.sh`
asserts the pipeline numbers the docs quote; `native/test/pty_smoke.py` drives the
real UI through ten scripted sessions (keys, mouse clicks, drag, wheel, resize,
command line, diff mode); the headless frame dumps in `../shots/` come from that
same drawing code.

That leaves **three** Windows-specific things, and each is now covered in the
strongest way available on a machine that is not running Windows:

| Windows-specific code | how it is covered |
|---|---|
| `win_key.c` — virtual key → `Key`, modifiers, AltGr, surrogates | **unit tested** (`make winkeys`, 44 checks, part of `make check`) |
| `term.c`'s Win32 half — console modes, `WriteConsoleW`, mouse, resize, Ctrl handler, VT probe | **type-checked**: `make wintest` compiles every source with `-D_WIN32` against declaration-only stand-ins for `<windows.h>` and `<io.h>` in `native/test/inc/`, catching wrong API names, argument counts, types and struct fields |
| `build.bat` / `build.ps1` — the sources list and flags | the source list is **checked** against the Makefile's by `make winsrc` (part of `make check`); the flags are checked by `build.bat check` on the machine that runs it |

What none of that can check is behaviour on a real console. The things most
likely to surprise, in order:

* a terminal that refuses `ENABLE_VIRTUAL_TERMINAL_PROCESSING` — now detected,
  reported, and the UI refuses to start rather than painting the screen with
  escapes (see **What the terminal needs**);
* partial writes from `WriteConsoleW`, which the console layer handles by looping
  until the whole frame is out (a short write silently truncating a frame is the
  classic way a hand-written console renderer corrupts itself);
* the exact sequence of `MOUSE_EVENT` records a given terminal emulator sends for
  a drag — `term.c` treats a held first button on `MOUSE_MOVED` as a press, which
  is what conhost and Windows Terminal do, but a novel terminal might not.

If `build.bat` fails, `build.bat check` is the first thing to run: it separates
"the compiler rejected a source" from "the binary is wrong". If it cannot find
the examples, it is because it looks in `..\examples` — run it from `native\`,
which is where the compiler puts `prism.exe` anyway.

`make winsrc` / `python3 native/test/check_sources.py` is the other half of that
story: it parses the source lists out of the Makefile, `build.bat`, `build.ps1`
and this page, and fails if they disagree. It printed

```
build.bat   MISMATCH: 12 sources
            missing: deflate.c win_key.c
```

for the version that shipped before this fix, so it does catch the real thing. The error, if there
is one, will be in one of the three rows above — nothing else in the tree is
platform-specific. Please open an issue with the `build.bat check` output.
