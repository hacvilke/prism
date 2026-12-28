# The PRISM Language Reference

> Implemented twice: the C99 build in `native/` (the one to use —
> `prism.exe`, no Python) and the Python reference in `prism/`. Both accept
> exactly the grammar below.

**PRISM** is a small programming language with exactly one job: take 3D geometry,
throw away the parts that do not affect the picture, and render what is left.
There is no general-purpose escape hatch, no plugins, no scene-graph library to
import. A `.prism` file *is* the pipeline.

```
mesh ball = sphere(radius: 1, segs: 64, rings: 32)   # 3968 triangles
optimize ball simplify(0.12)                          # ...now 476
place ball material clay
render "out/sphere.png"
```

That is a complete program. It builds a sphere, removes 88% of its triangles
with quadric error metric decimation, and writes a PNG.

---

## 1. Design rules

Three rules explain almost every decision in the language.

1. **Geometry is the only value that matters.** Numbers, vectors and colours
   exist to parameterise meshes. There are no strings other than file paths, no
   dictionaries, no user functions, no loops. If you want a loop, write a
   program that generates a `.prism` file — that is what `copy()` and `merge()`
   are for.
2. **Optimisation is syntax, not a library call.** `optimize` is a statement with
   a dedicated grammar and a fixed set of passes the compiler knows by name. The
   parser will not let you mistype one.
3. **The file describes a render.** A `.prism` program that does not end in
   `render` still runs (it just builds and measures geometry), but the language
   assumes you want pixels.

## 2. A program

A program is a sequence of statements, one per line. Blank lines and comments
are ignored. Statements are executed top to bottom; there is no `main`, no
control flow, no functions.

```
canvas 640 360 aa 2 bg #10141c     # statement
                                   # blank line
# a comment runs to end of line
```

### Lexical rules

| Token | Form | Notes |
|---|---|---|
| Number | `1`, `2.5`, `.5`, `3e-4` | all numbers are floats |
| Colour | `#rrggbb` | **exactly** six hex digits |
| String | `"out/shot.png"` | used for paths and `print`; `\"` and `\\` escape |
| Name | `ball`, `lod_08`, `clay` | letters, digits, underscore; cannot start with a digit |
| Symbol | `( ) , = : + - * / %` | |
| Comment | `#` … end of line | |

The colour/comment collision is resolved by counting: a `#` followed by exactly
six hex digits is a colour, **anything else** after `#` is a comment. `#fff` is
therefore a comment, not a short colour. This is the language's one lexical
quirk, and it is deliberate — it keeps `#` available for the thing you type
most.

Statements are newline-terminated. There is no semicolon, no line continuation,
with one exception: an `optimize` pipeline continues onto the following lines
for as long as each line begins with a pass the language knows:

```
optimize ball
  weld(1e-5)
  dedupe()
  simplify(0.12)
```

That is three passes, one statement.

---

## 3. Statements

### `canvas` — the framebuffer

```
canvas 640 360 aa 2 bg #10141c
```

| field | default | meaning |
|---|---|---|
| width, height | 640 × 360 | output resolution in pixels |
| `aa n` | 2 | supersampling factor per axis: renders at n×n the resolution, then box-filters down. 1 = off, 4 = expensive and lovely |
| `bg #rrggbb` | `#0d1016` | backdrop colour; a gradient and vignette are applied on top of it |

### `camera` — the only camera

```
camera at (0, 1.6, 4.2) look (0, 0, 0) fov 40
```

`fov` is the **vertical** field of view in degrees. `up` may be overridden but
defaults to `(0, 1, 0)`. One camera, one view: if you need several views, render
several files.

### `sun` — directional light

```
sun dir (-0.5, -1.0, -0.5) color #fff2dd intensity 0.9 shadow
```

`dir` is the direction the light **travels** (so `(-0.5, -1, 0.5)` comes from
above, from the left, and from behind the camera). Suns are additive; three of
them (key / fill / rim) are a good default and PRISM installs three if you
declare none.

- `shadow` — this sun casts a shadow map. If no sun says `shadow`, the brightest
  one casts. `noshadow` explicitly opts out.

### `light` — point light

```
light spark at (1.6, 1.2, 1.4) color #ffd9a0 power 2.0
```

A bare point light with inverse-square falloff. Cheap, useful for a warm kicker.

### `material`

```
material jade color #1fae93 spec 0.7 shine 70
```

| field | default | meaning |
|---|---|---|
| `color` | mid grey | base albedo |
| `spec` | 0.35 | specular weight |
| `shine` | 24 | Blinn-Phong exponent |
| `emissive` | 0 | additive self-illumination |

Materials are named and then referenced by `place`. Objects placed without a
material cycle through a built-in palette.

### `mesh` — build geometry

```
mesh ball = sphere(radius: 1, segs: 64, rings: 32)
mesh gem  = copy(ball)
```

The right-hand side is an expression (see §5). A `mesh` statement stores the
result under a name; declaring the same name twice replaces it. Meshes are
mutable — `optimize` rewrites the one you named.

### `load` — geometry from disk

```
load rock from "assets/rock.obj"
```

Equivalent to `mesh rock = obj("assets/rock.obj")`. Wavefront OBJ only:
`v` and `f`, polygons triangulated by fan, negative indices supported, vertex
normals and materials ignored (PRISM recomputes normals). Paths resolve relative
to the directory containing the `.prism` file.

### `optimize` — the point of the language

```
optimize ball
  weld(1e-5)
  dedupe()
  orient()
  simplify(0.12)
  smooth(50)
```

Passes run in order, each mutating the named mesh. Each pass prints a report
line (`simplify(0.12) -> 476 tris (1746 collapses, 0 rejected)`) so the file
doubles as a log. See §4 for the full table.

### `place` — put a mesh in the scene

```
place ball material jade at (-0.75, 0.95, 0.35) rot y 20 rot x -10 scale 0.8
```

Keywords, any order, all optional. Order of application is fixed:
**scale → rotations (left to right) → translation**. `place` copies the mesh, so
one mesh can be placed many times with different transforms. `rot` takes an axis
(`x`, `y`, `z`) and degrees and may be repeated.

### `render` — write a PNG

```
render "out/shot.png"
```

Renders the scene accumulated by `place` statements and writes a PNG (parent
directories are created). A program may render several files; later `place`
and `optimize` statements keep affecting the next render.

### `let` — name a value

```
let half = 0.5
let lift = 1.4 * half
```

Binds the result of an expression. Useful for constants used in several places.

### `stats` / `print` — look at things

```
stats            # every mesh in the file
stats ball       # one mesh, with its optimisation history
print lift       # any expression
```

`stats` prints vertices, triangles, the original triangle count, percentage
saved and the estimated GPU footprint (12 B position + 12 B normal per vertex,
12 B per triangle).

---

## 4. Optimisation passes

| pass | arguments | what it does |
|---|---|---|
| `weld(eps)` | ε (default 1e-4) | merge vertices within ε using a spatial hash; drop sliver and duplicate faces; reindex |
| `dedupe()` | — | drop repeated, collinear and zero-area triangles without touching positions |
| `orient()` | — | propagate consistent winding across the surface, then flip the shell outward if its signed volume is negative |
| `simplify(ratio)` | 0 < ratio ≤ 1 | quadric error metric edge collapse down to `ratio` × the current triangle count |
| `smooth(deg)` | angle (default 40) | set the shading crease angle: edges sharper than this shade flat, gentler ones smooth |
| `quantize(bits)` | 4–24 (default 16) | snap positions to a `bits`-wide integer grid and weld what lands together |
| `center()` | — | recentre on the origin and scale so the longest axis is 2.0 |
| `flip()` | — | reverse triangle winding |
| `mirror(axis)` | `x` / `y` / `z` | mirror across an axis, reversing winding to keep normals outward |
| `move(dx, dy, dz)` | three numbers | bake a translation into the vertices |
| `rotate(axis, deg)` | axis + degrees | bake a rotation into the vertices |

`move`, `rotate` and `mirror` are transforms, not simplifications, but they live
here on purpose: baking a static transform into geometry is the first
optimisation anybody ever does, and doing it in the pipeline keeps placed
geometry identical to what was measured.

### How `simplify` works

For every triangle, PRISM accumulates the plane quadric of its supporting plane
(weighted by area) into each of its three vertices — a 4×4 symmetric matrix that
measures squared distance from a point to that plane. For a candidate edge it
sums the two endpoint quadrics and solves for the position with minimum error;
the resulting cost prioritises which edge to collapse first. Collapses are
accepted only if

* the *link condition* holds — the two endpoints share at most two neighbours,
  which is what keeps the surface manifold instead of pinching,
* no incident triangle flips (the dot product of its normal before and after must
  stay above 0.2),
* boundary edges are pinned with a strong perpendicular quadric so open edges do
  not shrink away.

Collapsing a vertex does not delete triangles; it merges them, and triangles that
become degenerate are removed, which is where the triangle count drops.

---

## 5. Expressions

Expressions appear on the right of `mesh` and `let`, inside function calls, and
as statement arguments.

```
1.5                     number
"assets/gem.obj"        string
#7fd6c0                 colour  (a special three-vector)
(0, 1, 0)               vector
radius                  variable, defined by let/mesh
sphere(radius: 2)       call, with named or positional arguments
-scale * 2              unary minus, + - * / %
a * (1 - t)             grouping
```

Vectors and colours are both three-tuples of numbers, so `(1, 0, 0)` can be
passed where a colour is expected and vice versa. Arithmetic is elementwise
between two vectors, and broadcasts between a vector and a number. Colours are
clamped to 0–1 when used as colours.

### Built-in functions

| function | arguments (defaults) | result |
|---|---|---|
| `sphere` | radius 1, segs 24, rings 12 | UV sphere |
| `box` / `cube` | size 1 | axis-aligned cube |
| `torus` | major 1, minor 0.35, segs 32, rings 16 | torus in the XZ plane |
| `plane` | size 2, segs 1 | flat quad grid in the XZ plane |
| `cylinder` | radius 0.5, height 1, segs 24 | capped cylinder along Y |
| `cone` | radius 0.6, height 1.2, segs 24 | capped cone along Y |
| `obj` | path | Wavefront OBJ loader |
| `copy` | mesh | independent clone |
| `merge` | mesh, mesh | concatenation (indices rebased) |
| `sin cos tan sqrt abs min max clamp radians degrees vec` | numbers | scalar / vector maths |

Subdivision counts are the ones worth thinking about: `sphere(segs, rings)` is
`2 · segs · (rings − 1)` triangles, so `48 × 24` is 2208 and `96 × 48` is 9024.
Build it dense, then `simplify` down; that is what the language is for.

---

## 6. The rendering model

* **Rasteriser.** Perspective projection, near-plane clipping, per-pixel
  z-buffer. Triangles are drawn after cancelling perspective-correct
  interpolation of world position and normals.
* **Shading.** Blinn-Phong per pixel: hemispheric ambient (cool from above, dark
  from below), wrapped diffuse per sun, plus point lights with inverse-square
  falloff. Two-sided: a triangle is lit from whichever side the camera is on.
* **Normals.** Area-weighted vertex normals, blended with flat face normals by
  the crease angle from `smooth()`. That is why `smooth(18)` and `smooth(70)`
  change the look of the same geometry so much.
* **Shadows.** The brightest sun builds an orthographic depth map in light space
  (`512²` by default). Receivers are offset along their own normal by two texels
  before the depth comparison, and the result is filtered with 3×3 PCF — that
  combination is what keeps a flat floor from shadow-acne-ing itself. Point
  lights do not cast shadows.
* **Output.** Exposure 1.05, ACES filmic tone curve, sRGB-ish gamma 1/2.2,
  box-filtered supersampling, written as an 8-bit PNG. No image library is used;
  the PNG encoder is ~25 lines of zlib.

There is no texture mapping, no reflections, refraction, transparency, fog or
anti-aliased geometry. Those are the honest limits of the renderer.

---

## 7. Errors

The language is strict on purpose — a typo should never silently cost you
geometry.

```
$ prism run broken.prism
broken.prism: syntax error: line 7, col 14: unknown statement 'optimise'
  optimise ball simplify(0.2)
             ^
$ prism run broken.prism
broken.prism: runtime error: broken.prism:9: unknown mesh 'bal' (known meshes: ball, gem)
$ prism run broken.prism
broken.prism: runtime error: broken.prism:11: unknown optimization pass 'simplfy'.
  available: weld, dedupe, orient, simplify, smooth, crease, quantize, center, flip, mirror, move, rotate
```

---

## 8. What the language refuses to do

* **No user-defined functions or loops.** The scene is written, not computed.
  Generative modelling is a different language's problem.
* **No texture or animation support.** PRISM optimises a *static* mesh for a
  *single* frame; that constraint is what lets it bake transforms and quantise
  positions.
* **No scene graph, no instancing API.** `place` copies. If you place a mesh
  200 times, you pay for 200 copies — deliberately, because the whole point is
  to measure what you actually send to the GPU.
* **No mutable control flow between statements.** Execution is linear, so the
  output of `stats` at line 10 always describes the mesh as of line 10.
