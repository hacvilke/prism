# The PRISM terminal UI

`prism` with no arguments (or `prism ui FILE`) opens a full-screen terminal
application. It is the front end of the whole tool: you read the program, watch
the optimisation pipeline run, inspect the meshes it produced, and orbit the
render — all without leaving the terminal and without Python being installed.

It needs no curses library. `native/term.c` is PRISM's own console layer
(Win32 console API on Windows, `termios` elsewhere) and `native/tui.c` draws
every pixel of it into a diffed cell buffer.

```
┌ ▚PRISM 1.0.0 │ examples/04_cleanup.prism ─────────── 5 passes  523 tris  0.3 ms ┐
│ 1 Editor  2 Render  3 Mesh  4 Passes  5 Stats  6 Help        ? help  : cmd  q │
├─ examples/04_cleanup.prism ────────────────┬─ render ────────────────────────┤
│ 30  optimize gem                           │                                  │
│ 31    weld(1e-4)                           │        (the actual scene,        │
│ 32    dedupe()                             │         as block glyphs)         │
│ 33    orient()                             │                                  │
│ 34    simplify(0.55)                       ├─ scene ──────────────────────────┤
│ 35    smooth(0)                            │ 3 objects  3 suns  0 lights      │
├─ log ──────────────────────────────────────┴──────────────────────────────────┤
│   0ms  material clay: #35c3a4 spec=0.55 shine=46                              │
│  27ms    optimize ball: weld(1e-05) -> 1986 verts                             │
└─ 1-6 views  space play/pause  ← → step  r re-run  : command     Editor 120x34 ┘
```

## The six views

**1 · Editor** — the program with syntax colouring: statement keywords, pass
names, primitives, literals, and `#rrggbb` colours painted as actual swatches.
A caret marks the statement the pipeline has reached, so the replay doubles as
a walkthrough of the file. Beside it: a live preview of the scene and a summary
of what the program built.

`e` puts the caret line into an editor: type, use the arrows, enter commits and
re-runs the whole program (the timeline, log and render all rebuild), esc
abandons the change. That is the whole workflow this language exists for —
change `simplify(0.12)` to `simplify(0.5)` on line 23 of the sphere example,
press enter, and watch it settle at 1,984 triangles instead of 476.

**2 · Render** — the render pane at full size. This is the same C rasteriser
that writes `out/*.png`, projected into the terminal: each cell is two vertical
pixels (half blocks) or four (quadrant blocks) so a 80×24 terminal shows a
160×96 image. Arrow keys or the mouse orbit, `+`/`-` zoom, `v` cycles
shaded/normals/depth/wire, `w` overlays the wireframe, `a` supersamples,
`u` switches block mode, `c` writes the preview out as a PNG.

**3 · Mesh** — an inspector for every mesh in the program: vertex and triangle
counts, how many were removed, surface area, volume, unique edges, memory,
bounds, a vertex-valence histogram, where the mesh ended up in the scene, the
pass history that produced it, and a thumbnail of the final geometry. `s`
writes it out as `.obj`.

**4 · Passes** — the reason the UI exists. Every optimisation pass is recorded
with its report, its duration and a snapshot of the mesh, then replayed: rows
fill in one at a time, the log scrolls past underneath in step, and the preview
morphs from the source mesh to the optimised one. Scrub with `←`/`→`, press
`d` for a before/after diff of the selected pass.

**5 · Stats** — the summary table: per-mesh savings with bars, totals, where
the triangles actually go in the scene, and per-pass timings.

**6 · Help** — the key map, in the program, so you never need this file.

## Replay, not fakery

The program runs once, immediately, and everything the UI shows is recorded
from that run: the real report string of each pass, its real duration in
milliseconds, and a snapshot of the mesh taken the moment the pass returned.
The replay only paces the *presentation* of those facts — the timeline bar at
the bottom of the screen is a scrubbable history, not a progress bar for work
in flight. Press `r` to run again, or `G` to jump to the end.

Because the snapshots are real, the diff view is real: `d` on
`simplify(0.03)` shows the torus before and after 8,000 collapses.

## The command line

`:` opens a single-line prompt. It accepts UI commands and, failing that, any
PRISM statement evaluated against the live scene:

```
:run                 re-run the program
:open examples/01_sphere.prism
:save out/ball.obj   save the selected mesh
:lod 0.5             scale every simplify() ratio and re-run
:view normals        change the render mode
:aa 2                supersample
:quit
:material test color #ff8800 spec 0.9 shine 80     <- the language, live
```

## Updating from inside the UI

If a newer release exists, the status bar shows `↑ 1.1.0` at the right and the
hint line gains `U update`. The check itself never runs while the UI is drawing:
it happens in the background, at most once a day, and the badge appears on the
next start. `U` leaves the alternate screen, installs the release, and tells you
to restart. See `docs/UPDATING.md`.

## Colour depth

The UI is designed in 24-bit colour, but it draws whatever the terminal can
actually show, and it decides that from the environment before the first frame:

| what the environment says | what PRISM emits |
|---|---|
| `COLORTERM=truecolor` or `24bit` | `38;2;r;g;b` / `48;2;r;g;b` |
| `WT_SESSION` set (Windows Terminal) | truecolor |
| `TERM_PROGRAM` = iTerm.app, Apple_Terminal, WezTerm, vscode | truecolor |
| `TERM` contains `256` | `38;5;n` / `48;5;n`, nearest of the xterm-256 palette |
| anything else, including a plain `cmd.exe` window | the 16 console colours |
| `NO_COLOR` set | no colour at all |

The 16-colour path picks the nearest of those sixteen colours, so the dark
background stays dark and the teal accent stays a teal. Version 1.2.0 did not:
it computed `30 + (rgb & 7)`, taking the low three bits of a 24-bit colour as if
it were a palette index. `#0a0e14` became blue, and a photograph of the Windows
build was a teal screen with a rainbow in the render pane. It survived every
screenshot because screenshots come from the cell dump (`--dump`), which stores
full RGB and never reaches the palette code. Two tests now cover it:

    make -C native colortest          # the quantiser, against the palette
    python3 native/test/term_colors.py # the bytes the UI really writes, per depth

`term_colors.py` drives the real binary through a pty at each depth and asserts,
among other things, that the dominant background in 16-colour output is
*black* - which is the check that would have failed in 1.2.0.

![the same frame through the old formula and the fixed one](../shots/palette_fix.png)

Both halves are the same 16-colour console: on the left the 1.2.0 formula turned
the background cyan and the render pane into noise; on the right the quantiser
puts the theme back on the nearest console colours.

The second thing that photograph showed was the frame running off the right edge
with the bottom row missing. That was not the layout - it was conhost's screen
buffer being larger than the window while ANSI cursor addressing is in *buffer*
coordinates. PRISM now shrinks the buffer to the window when they disagree, so
row 34 is the row you can see.

## Responsiveness

The layout adapts: below 92 columns the editor column collapses, the log panel
shrinks to nothing under 20 rows, and the inspector drops its thumbnail when
there is no room for it. Everything degrades further to plain ASCII with
`PRISM_ASCII=1`, and further again to 16 colours if the terminal cannot do
24-bit.

The **editor tab is always a split** — source left, render right — from 92
columns down to 44, where it becomes 54/46 and drops the facts panel and the
render legend. `x` cycles auto → code only → code + render.

Below **72 columns** the chrome — not the views — goes compact, which is what a
phone looks like (`docs/TERMUX.md`): unselected tabs collapse to their number
(`1 2 3 [4 Passes] 5 6`), the title bar shows a basename instead of a path, the
status bar keeps one short line of keys and the size, the source gutter drops
its line numbers under ~40 usable columns, and the inspector turns its
vertex-valence histogram into a single line rather than drawing bars it has no
rows for. Under 32×9 the UI says `need 32x9, have 24x8` and nothing else.

## Screenshots

`../shots/` holds real frames — they are produced by dumping the UI's own cell
buffer headlessly (`prism ui --dump frame.txt --size 132x38 --tab 3 ...`) and
rasterising it, so they are the actual drawing code, not mockups.
`../tui.html` collects them with annotations.
