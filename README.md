# PRISM

[![ci](https://github.com/hacvilke/prism/actions/workflows/ci.yml/badge.svg)](https://github.com/hacvilke/prism/actions/workflows/ci.yml)
[![release](https://github.com/hacvilke/prism/actions/workflows/release.yml/badge.svg)](https://github.com/hacvilke/prism/releases/latest)

**A programming language whose only purpose is to optimize 3D objects and render them.**

## Get a build

Windows users do not need a compiler. Every release carries a single
`prism-windows-x64.exe` — static CRT, no DLLs, no installer:

**→ [Latest release](https://github.com/hacvilke/prism/releases/latest)** — download, run `prism.exe`.
(Also `prism-linux-x64`, `prism-linux-aarch64` and, for phones,
`prism-android-aarch64` — `bash install.sh --prebuilt` fetches the right one.)

Then keep it current from the program itself:

```
prism update --check     # is there a newer release?
prism update             # install it (replaces only the exe, keeps the old one as .old)
```

The terminal UI runs the same check in the background once a day and shows a
`* 1.2.0` badge in its status bar when a newer build exists. Nothing is ever
downloaded or replaced without you running `prism update`.

One job, done in one file: build geometry, throw away the triangles that don't
affect the picture, place what's left, and write a PNG.

**[▚ Live site](https://hacvilke.github.io/prism/)** — the one-page tour, the
[terminal UI tour](https://hacvilke.github.io/prism/tui.html), the
[gallery](https://hacvilke.github.io/prism/gallery.html) and the
[docs](https://hacvilke.github.io/prism/docs/), all served from this repo.
The same files are in the repository (`index.html`, `tui.html`, `gallery.html`)
and work offline — every image is inlined, nothing is fetched.

```
canvas 640 360 aa 2 bg #10141c
camera at (0, 0.9, 4.5) look (0, 0, 0) fov 34

mesh ball = sphere(radius: 1, segs: 64, rings: 32)   # 3968 triangles

optimize ball
  weld(1e-5)        # merge the 128 coincident pole vertices
  dedupe()          # drop repeated / zero-area triangles
  orient()          # consistent, outward-facing winding
  simplify(0.12)    # quadric error metric decimation -> 476 triangles
  smooth(50)        # raise the crease angle so 476 triangles still look round

place ball
render "out/01_sphere.png"
```

![A decimated sphere](out/01_sphere.png)

```
$ python3 -m prism run examples/01_sphere.prism
mesh ball: 2112 verts, 3968 tris
  optimize ball: weld(1e-5) -> 1986 verts
  optimize ball: dedupe() -> 3968 tris (0 removed)
  optimize ball: orient() -> flipped 0 tris, 3968 tris outward
  optimize ball: simplify(0.12) -> 476 tris (1746 collapses, 0 rejected)
  optimize ball: smooth(50) -> crease angle 50deg
place ball -> object #1 (476 tris)
render -> out/01_sphere.png  640x360  476 tri-draws  0.45s

mesh             verts    tris     was   saved       GPU
--------------------------------------------------------
ball               240     476    3968     88%   11.2 kB
```

---

## Native build — and the terminal UI

There is a second implementation, in **C99**, and it is the one to use:
one `prism.exe`, no Python, no curses, no libraries. Same language, same twelve
passes, same rasteriser, 7,500 lines.

```bash
cd native
make            # or: build.bat on Windows, then build.bat check (native/WINDOWS.md)
./prism         # the terminal UI
./prism run ../examples/04_cleanup.prism
```

The UI is the point. Six views — editor, render, mesh inspector, pass timeline,
stats, help — over a live replay of the optimisation pipeline: every pass with
its real report string, its real duration, and a snapshot of the mesh as it
existed at that moment, scrubbable with the arrow keys and diffable before/after.
Any line can be edited in place (`e`, change, enter) and the whole program
re-runs, so tuning `simplify()` is a keystroke rather than an edit-compile loop.

**[▚ tui.html](tui.html)** has the screenshots and the tour ·
**[index.html](index.html)** the overview ·
**[docs/TUI.md](docs/TUI.md)** is the guide ·
**[docs/UPDATING.md](docs/UPDATING.md)** how `prism update` works ·
**[native/WINDOWS.md](native/WINDOWS.md)** is the build.

![The pass timeline replaying](shots/03_passes.png)

The console layer is PRISM's own (`native/term.c`): the Win32 console API on
Windows, `termios` elsewhere, behind one interface — the TUI itself draws into a
diffed cell buffer and degrades from 24-bit colour to 256 to 16 to ASCII.

Checked against the Python reference: identical geometry, and a mean absolute
difference of 0.8/255 between the rendered PNGs. `native/check.sh` asserts the
numbers this README quotes.

It also builds on a phone. In Termux:

```bash
cd prism && bash install.sh
```

which installs `clang` and `make` if they are missing, builds, checks itself, and
puts a `prism` launcher on PATH (`--extra-keys` adds Esc/Ctrl/arrows to the
Termux keyboard; `--uninstall` takes it back out). On a phone the editor tab is
the whole IDE: **code on the left, the render it produces on the right**, down to
44 columns, with the chrome compacting below 72 (numbers-only tabs, basename
paths, short hints) and `x` to give one pane or the other the space. See
**[docs/TERMUX.md](docs/TERMUX.md)**; `make android` cross-checks all three
Android ABIs with an NDK if you have one.

---

## Quick start — the Python reference implementation

The original implementation is kept alongside the C one; it is what the tests
and the pass-by-pass numbers were written against.

```bash
python3 -m prism run examples/01_sphere.prism    # logs every pass, writes a PNG
python3 -m prism check examples/01_sphere.prism  # parse only
python3 -m prism ast  examples/01_sphere.prism   # dump the AST
python3 -m unittest discover -s tests            # 30 tests, ~2 s
python3 tools/build_gallery.py                   # rebuild gallery.html (~30 s)
```

Requires Python 3.11+ and numpy. No other dependencies: the lexer, parser,
optimiser, rasteriser, shadow mapper and PNG encoder are all in `prism/`
(~2,470 lines).

Open **`gallery.html`** for all five example programs rendered, with their
source and console output side by side.

## The gallery

| example | what it shows |
|---|---|
| `01_sphere.prism` | 3968 → 476 triangles on a sphere |
| `02_lods.prism` | a five-step LOD ladder from one dense torus |
| `03_stilllife.prism` | a composed scene: materials, point light, shadow map |
| `04_cleanup.prism` | repairing a broken OBJ export (duplicate verts, inverted faces, slivers) |
| `05_tour.prism` | every statement in the language, once each |

![A level-of-detail ladder](out/02_lods.png)
![A composed scene](out/03_stilllife.png)

## The language, in full

Statements, one per line. Thirteen of them.

| statement | purpose |
|---|---|
| `canvas W H aa N bg #rrggbb` | resolution, supersampling, backdrop |
| `camera at (x,y,z) look (x,y,z) fov deg` | the one camera |
| `sun dir (x,y,z) color #rrggbb intensity n [shadow]` | directional light |
| `light name at (x,y,z) color #rrggbb power n` | point light |
| `material name color #rrggbb spec n shine n` | surface material |
| `mesh name = <expression>` | build geometry |
| `load name from "file.obj"` | geometry from disk |
| `let name = <expression>` | bind a number or vector |
| `optimize name <pass>(...) <pass>(...)` | the optimisation pipeline |
| `place name [material m] [at (x,y,z)] [rot axis deg] [scale s]` | instance into the scene |
| `render "path.png"` | write the image |
| `stats` / `print <expr>` | inspect geometry and values |

Twelve optimisation passes: `weld`, `dedupe`, `orient`, `simplify`, `smooth`,
`quantize`, `center`, `flip`, `mirror`, `move`, `rotate`, `crease`. Full
reference with grammar, semantics and the shading model:
**[docs/LANGUAGE.md](docs/LANGUAGE.md)**.

## How it works

```
source ──▶ lexer ──▶ parser ──▶ AST ──▶ runtime ──┬──▶ mesh builders (primitives, OBJ)
                                                  ├──▶ optimization passes  (optimize.py)
                                                  └──▶ scene ──▶ rasteriser ──▶ PNG
```

```
prism/
  lexer.py      tokens; the six-hex-digit colour / comment rule
  parser.py     recursive-descent parser, line-oriented statements, nice errors
  mesh.py       Mesh container, primitives, OBJ load/save, normals
  optimize.py   weld, dedupe, orient, QEM simplify, quantize, bake transforms
  render.py     perspective rasteriser, z-buffer, Blinn-Phong, shadow maps, ACES
  runtime.py    the interpreter: values, materials, placements, stats tables
  png.py        25-line PNG encoder (zlib + CRC)
  cli.py        `run`, `check`, `ast`
tests/          30 unit tests covering the lexer through the renderer
tools/          gallery builder
examples/       five programs + a deliberately broken OBJ
docs/           the language reference
```

The interesting part is `simplify`: it is quadric error metric edge collapse.
Each vertex accumulates the 4×4 plane quadrics of its incident triangles; the
cost of collapsing an edge is the error at the optimal merged position. Collapses
are rejected if they would break the manifold link condition, flip a triangle,
or shrink a boundary. That is why the 3%-of-original torus in `02_lods` still
has a recognisable silhouette.

## What it deliberately is not

* not a general-purpose scripting language — no loops, no user functions;
* no textures, no reflections, no transparency, no animation;
* one camera, one frame, one output file per `render` statement.

Those limits are the design: because PRISM only ever optimises a *static* mesh
for a *single* frame, it can bake transforms into geometry, quantise positions to
an integer grid, and measure exactly what it saved.

## Licence

MIT.
