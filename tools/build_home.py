#!/usr/bin/env python3
"""Build index.html - the PRISM homepage.

Self-contained: every image is embedded as a data URI, every byte of CSS and JS
is inline, nothing is fetched. The pipeline log it replays is captured from a
real run of the native binary, and the screenshots are real frames of the TUI.
"""
import base64
import html
import io
import os
import re
import subprocess

from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "index.html")

# --------------------------------------------------------------------- assets
def data_uri(path, width=None, fmt="JPEG", quality=88):
    im = Image.open(path).convert("RGB")
    if width and im.width > width:
        im = im.resize((width, round(im.height * width / im.width)), Image.LANCZOS)
    buf = io.BytesIO()
    if fmt == "JPEG":
        im.save(buf, "JPEG", quality=quality, optimize=True, progressive=True)
        mime = "image/jpeg"
    else:
        im.save(buf, "PNG", optimize=True)
        mime = "image/png"
    return "data:%s;base64,%s" % (mime, base64.b64encode(buf.getvalue()).decode())


def shot(name, width=980, fmt="PNG"):
    return data_uri(os.path.join(ROOT, "shots", name), width, fmt)


# ------------------------------------------------------------ highlighting
RESET = "</span>"


def esc(t):
    return html.escape(t, quote=False)


def highlight_prism(src):
    """A tiny classifier matching the TUI's own syntax colours."""
    kws = {"canvas", "camera", "sun", "light", "material", "mesh", "let", "optimize",
           "place", "render", "stats", "print", "load"}
    passes = {"weld", "dedupe", "orient", "simplify", "smooth", "quantize", "center",
              "flip", "mirror", "move", "rotate", "crease"}
    builtins = {"sphere", "box", "cube", "torus", "plane", "cylinder", "cone", "obj",
                "copy", "merge", "sin", "cos", "tan", "sqrt", "abs", "min", "max",
                "clamp", "radians", "degrees", "vec"}
    mods = {"at", "look", "up", "fov", "dir", "color", "intensity", "power", "spec",
            "shine", "emissive", "shadow", "noshadow", "aa", "bg", "from", "segs",
            "rings", "radius", "size", "height", "major", "minor", "material",
            "rot", "x", "y", "z"}
    out = []
    for line in src.split("\n"):
        i = 0
        buf = []
        while i < len(line):
            ch = line[i]
            if ch == "#" and not re.match(r"#[0-9a-fA-F]{6}", line[i:i + 7]):
                buf.append('<span class="c">%s</span>' % esc(line[i:]))
                i = len(line)
                continue
            m = re.match(r"#[0-9a-fA-F]{6}", line[i:i + 7])
            if m:
                h = m.group(0)[1:]
                r, g, b = (int(h[k:k + 2], 16) / 255.0 for k in (0, 2, 4))
                lum = 0.2126 * r + 0.7152 * g + 0.0722 * b
                cls = "hex dark" if lum < 0.42 else "hex"
                buf.append('<span class="%s" style="--sw:#%s">%s</span>' % (cls, h, m.group(0)))
                i += 7
                continue
            if ch == '"':
                j = line.find('"', i + 1)
                j = len(line) if j < 0 else j + 1
                buf.append('<span class="s">%s</span>' % esc(line[i:j]))
                i = j
                continue
            m = re.match(r"\d+(?:\.\d+)?(?:[eE][-+]?\d+)?", line[i:])
            if m:
                buf.append('<span class="n">%s</span>' % m.group(0))
                i += len(m.group(0))
                continue
            m = re.match(r"[A-Za-z_][A-Za-z0-9_]*", line[i:])
            if m:
                w = m.group(0)
                cls = ("k" if w in kws else "p" if w in passes else
                       "b" if w in builtins else "m" if w in mods else None)
                buf.append('<span class="%s">%s</span>' % (cls, w) if cls else esc(w))
                i += len(w)
                continue
            buf.append(esc(ch))
            i += 1
        out.append("".join(buf))
    return "\n".join(out)


# ------------------------------------------------------------------- content
EXAMPLE = open(os.path.join(ROOT, "examples", "04_cleanup.prism")).read()
EXAMPLE = "\n".join(l for l in EXAMPLE.split("\n") if not l.startswith("# "))
EXAMPLE = EXAMPLE.lstrip("\n")
EXAMPLE_LINES = EXAMPLE.split("\n")[:34]

PASSES = [
    ("weld", "weld(eps)", "merge vertices closer together than eps, and drop the slivers that leaves"),
    ("dedupe", "dedupe()", "remove repeated, degenerate and zero-area triangles"),
    ("orient", "orient()", "flood-fill the surface and flip anything inside-out"),
    ("simplify", "simplify(ratio)", "quadric error metric edge collapse down to a triangle budget"),
    ("smooth", "smooth(deg)", "set the crease angle used to average vertex normals when shading"),
    ("quantize", "quantize(bits)", "snap positions to a grid so indices fit in 16 bits"),
    ("center", "center()", "move the origin to the middle of the bounding box"),
    ("flip", "flip(axis)", "mirror the winding of every face"),
    ("mirror", "mirror(axis)", "reflect geometry across an axis"),
    ("move", "move(x,y,z)", "translate the mesh"),
    ("rotate", "rotate(axis,deg)", "bake a rotation into the vertices"),
    ("crease", "crease(deg)", "alias for smooth, kept for readability"),
]

STATEMENTS = [
    ("canvas W H aa N bg #rrggbb", "resolution, supersampling, backdrop"),
    ("camera at (x,y,z) look (x,y,z) fov deg", "the one camera"),
    ("sun dir (x,y,z) color #rrggbb intensity n [shadow]", "directional light"),
    ("light name at (x,y,z) color #rrggbb power n", "point light"),
    ("material name color #rrggbb spec n shine n", "surface material"),
    ("mesh name = expression", "build geometry"),
    ("load name from \"file.obj\"", "geometry from disk"),
    ("let name = expression", "bind a number or a vector"),
    ("optimize name pass() pass() …", "the optimisation pipeline"),
    ("place name [material m] [at (x,y,z)] [rot axis deg] [scale s]", "instance into the scene"),
    ("render \"path.png\"", "write the image"),
    ("stats / print expr", "inspect geometry and values"),
]

STATS = [("13", "statements in the language"), ("12", "optimisation passes"),
         ("7,500", "lines of C99, all of it ours"), ("0", "dependencies to link"),
         ("15×", "smaller PNGs than stored deflate")]


def log_lines():
    """The real console output of `prism run examples/04_cleanup.prism`."""
    try:
        out = subprocess.run([os.path.join(ROOT, "native", "prism"), "run",
                              "examples/04_cleanup.prism"],
                             cwd=ROOT, capture_output=True, text=True, timeout=120).stdout
    except Exception:
        out = ""
    lines = []
    for raw in out.split("\n"):
        if not raw.strip():
            continue
        cls = ""
        if raw.startswith("  optimize"):
            cls = "pass"
        elif raw.startswith("place"):
            cls = "place"
        elif raw.startswith("render ->"):
            cls = "done"
        elif raw.startswith("mesh ") or raw.startswith("material "):
            cls = "def"
        # drop the trailing summary table, it is repetitive on a homepage
        if raw.startswith("mesh  ") or set(raw.strip()) <= set("-"):
            continue
        if re.match(r"^(floor|raw|gem)\s+\d", raw) or raw.startswith("placements:"):
            continue
        if raw.startswith("render out/"):
            continue
        lines.append((cls, raw))
    return lines[:16]


LOGLINES = log_lines()


CSS = open(os.path.join(ROOT, "tools", "home.css")).read()


def build():
    parts = []
    add = parts.append

    add("<!doctype html><html lang='en'><head><meta charset='utf-8'>")
    add("<meta name='viewport' content='width=device-width, initial-scale=1'>")
    add("<title>PRISM — a language that optimises 3D objects and renders them</title>")
    add("<meta name='description' content='PRISM is a small programming language, with its own "
        "optimiser, rasteriser, PNG encoder and terminal UI, written in C99 with no dependencies.'>")
    add("<style>" + CSS + "</style></head><body>")

    # ---------------------------------------------------------------- nav
    add("""<nav><div class="wrap">
      <a class="brand" href="#top"><span class="mark">▚</span> PRISM</a>
      <div class="links">
        <a href="#language">Language</a>
        <a href="#pipeline">Optimiser</a>
        <a href="tui.html">Terminal UI</a>
        <a href="gallery.html">Gallery</a>
        <a href="#build">Build</a>
      </div>
    </div></nav>""")

    # --------------------------------------------------------------- hero
    add('<header id="top"><div class="wrap">')
    add('<p class="eyebrow"><span class="dot"></span> C99 · native Windows · zero dependencies</p>')
    add("<h1><span>A programming language</span> <span>for making 3D objects</span> "
        "<em>cheap to draw.</em></h1>")
    add("<p class='lede'>PRISM is not a C library with a config file. It is a language with its own "
        "lexer, parser and interpreter, thirteen statements and twelve optimisation passes — "
        "and it owns the whole rest of the pipeline too: the mesh <em>simplifier</em>, the "
        "rasteriser, the PNG encoder and the terminal it draws itself in.</p>")
    add("<p class='lede sub'>You write what the object <em>is</em>. PRISM works out what it can "
        "throw away without changing the picture.</p>")
    add('<div class="cta">'
        '<a class="btn primary" href="tui.html">Watch the optimiser think <span>→</span></a>'
        '<a class="btn" href="docs/LANGUAGE.md">Read the language</a>'
        '<a class="btn ghost" href="#build">Build it</a></div>')
    add('<div class="stats">')
    for big, small in STATS:
        add('<div><b>%s</b><span>%s</span></div>' % (big, small))
    add("</div>")
    add("</div></header>")

    # --------------------------------------------------------- hero screen
    add('<div class="wrap hero-shot"><figure class="frame">')
    add('<div class="bar"><i></i><i></i><i></i><span>prism ui examples/01_sphere.prism</span></div>')
    add('<img alt="The PRISM terminal UI replaying an optimisation pipeline" src="%s">' % shot("03_passes.png", 1180))
    add("</figure><figcaption>The pass timeline, mid-replay: every pass with its real report "
        "string, its real duration and a snapshot of the mesh as it was when that pass returned. "
        "<a href='tui.html'>More of the terminal UI →</a></figcaption></div>")

    # ---------------------------------------------------------- the language
    add('<section id="language"><div class="wrap">')
    add('<p class="kicker">01 — the language</p>')
    add("<h2>Yes, it is a real language. The C is only the implementation.</h2>")
    add("<p class='body'>There is a lexer that knows a <code>#rrggbb</code> colour literal from a "
        "<code>#</code> comment, a recursive-descent parser that points a caret at the exact "
        "column it choked on, an AST, and an interpreter that walks it. Thirteen statements, "
        "no loops and no user functions — because the job is not general-purpose programming, "
        "it is describing geometry and what to do with it.</p>")
    add('<div class="cols">')
    add('<div class="code-card"><div class="chead"><span>examples/04_cleanup.prism</span>'
        '<span class="tag">PRISM</span></div><pre class="code">')
    # line numbers + highlighted code
    add("\n".join('<span class="ln">%2d</span>%s' % (i + 1, l)
                  for i, l in enumerate(highlight_prism("\n".join(EXAMPLE_LINES)).split("\n"))))
    add("</pre></div>")
    add('<div class="side"><h3>Thirteen statements</h3><table class="stmts">')
    for sig, why in STATEMENTS:
        add("<tr><td><code>%s</code></td><td>%s</td></tr>" % (esc(sig), why))
    add("</table></div></div>")
    add("</div></section>")

    # --------------------------------------------------------- the pipeline
    add('<section id="pipeline"><div class="wrap">')
    add('<p class="kicker">02 — the optimiser</p>')
    add("<h2>What actually happens when you type <code>optimize</code></h2>")
    add("<p class='body'>Passes run in the order you write them and each one reports exactly what "
        "it did. <code>simplify</code> is quadric error metric edge collapse: every vertex "
        "accumulates the quadrics of its incident planes, the cost of collapsing an edge is the "
        "error at the merged position, and a collapse is refused if it would break the manifold "
        "link condition, flip a triangle or shrink a boundary.</p>")
    add('<div class="cols two">')
    add('<div class="term-card"><div class="chead"><span>console</span>'
        '<button id="replay" class="run">▶ run</button></div>'
        '<pre id="term" class="term" aria-live="polite">%s</pre></div>' % "".join(
            "<div class='line %s'>%s</div>" % (c, esc(t)) for c, t in LOGLINES))
    add('<div class="renders"><figure class="pair">'
        '<img alt="The gem as exported, before optimisation" src="%s">'
        '<figcaption><b>as exported</b> 345 triangles, duplicated vertices, a ninth of the faces '
        'inside-out, slivers between them</figcaption></figure>'
        '<figure class="pair"><img alt="The gem after weld, dedupe, orient, simplify" src="%s">'
        '<figcaption><b>after five passes</b> 176 triangles, closed, outward-facing, volume '
        '4.047</figcaption></figure></div>' % (
            data_uri(os.path.join(ROOT, "out", "04_cleanup.png"), 760),
            data_uri(os.path.join(ROOT, "out", "01_sphere.png"), 760)))
    add("</div>")
    add('<table class="passes"><thead><tr><th>pass</th><th>call</th><th>what it does</th></tr>'
        '</thead><tbody>')
    for name, call, why in PASSES:
        add('<tr><td><span class="pill">%s</span></td><td><code>%s</code></td><td>%s</td></tr>'
            % (name, esc(call), why))
    add("</tbody></table>")
    add("</div></section>")

    # --------------------------------------------------------- the terminal
    add('<section id="terminal"><div class="wrap">')
    add('<p class="kicker">03 — the terminal</p>')
    add("<h2>Its own console layer, not ncurses</h2>")
    add("<p class='body'>A TUI that has to feel native on Windows cannot lean on curses. So "
        "<code>term.c</code> talks to the Win32 console directly — VT output mode, "
        "<code>ReadConsoleInputW</code> key, resize and mouse events, UTF-16 writes — and to "
        "<code>termios</code> and <code>poll()</code> everywhere else. Above it the TUI draws into "
        "a cell grid and ships only the cells that changed, which is why resizing is instant and "
        "an idle screen emits nothing. Renders are drawn into the terminal as block glyphs, "
        "two pixels per cell.</p>")
    add('<div class="strip">')
    for name, cap in [("02_render.png", "the renderer, in the terminal"),
                      ("05_mesh.png", "mesh inspector"),
                      ("04_diff.png", "before / after a pass")]:
        add('<figure><img alt="%s" src="%s"><figcaption>%s</figcaption></figure>'
            % (cap, shot(name, 620), cap))
    add("</div>")
    add('<p class="more"><a class="btn" href="tui.html">All ten screens, annotated →</a></p>')
    add("</div></section>")

    # ------------------------------------------------------------- build
    add('<section id="build"><div class="wrap">')
    add('<p class="kicker">04 — build it</p>')
    add("<h2>One command, no dependencies</h2>")
    add('<div class="cols three">')
    add("""<div class="build-card"><h3>Windows</h3><pre class="shell"><span class="cm"># no compiler? download the release binary</span>
prism-windows-x64.exe
prism.exe update          <span class="cm"># and it keeps itself current</span>

<span class="cm"># or build it: Visual Studio 2019/2022</span>
cd native
build.bat
prism.exe ui ..\\examples\\01_sphere.prism

<span class="cm"># or MSYS2 / w64devkit / mingw-w64</span>
build.bat gcc</pre>
<p class="note">Win32 console backend: virtual terminal output, key/resize/mouse
events, UTF-16 writes, <code>Ctrl-C</code> as a key event so the UI can restore
the screen. <a href="native/WINDOWS.md">WINDOWS.md</a></p></div>""")
    add("""<div class="build-card"><h3>Linux / macOS</h3><pre class="shell"><span class="cm"># termios backend</span>
cd native
make
./prism
./prism run ../examples/04_cleanup.prism

<span class="cm"># cross-compile the Windows binary</span>
make windows</pre>
<p class="note">Same sources minus the <code>#ifdef _WIN32</code> blocks.
<a href="native/check.sh">check.sh</a> asserts the numbers above.</p></div>""")
    add("""<div class="build-card"><h3>Android &middot; Termux</h3><pre class="shell"><span class="cm"># Termux, from F-Droid</span>
cd ~/prism
bash install.sh
bash install.sh --extra-keys
prism ui examples/03_stilllife.prism</pre>
<p class="note"><code>install.sh</code> fetches <code>clang</code> and
<code>make</code> if they are missing, builds, checks itself and puts a
<code>prism</code> launcher on PATH. On a phone the editor keeps <em>code on the
left, the render on the right</em> down to 44 columns.
<a href="docs/TERMUX.md">TERMUX.md</a></p></div>""")
    add("</div>")

    add('<div class="files"><h3>What is where</h3><table>')
    for path, what in [
        ("native/tui.c", "the six views, the cell buffer, the widgets"),
        ("native/term.c", "the console layer: Win32 and termios backends"),
        ("native/optimize.c", "the twelve passes, including QEM decimation"),
        ("native/render.c", "rasteriser: z-buffer, Blinn-Phong, shadow maps, ACES"),
        ("native/deflate.c", "DEFLATE compressor, so PNGs are 15× smaller"),
        ("native/png.c", "PNG writer on top of it"),
        ("native/lexer.c · parser.c", "the language itself"),
        ("native/runtime.c", "the interpreter: values, materials, placements"),
        ("docs/LANGUAGE.md", "grammar, semantics, shading model"),
        ("docs/TUI.md", "the terminal UI, view by view"),
        ("docs/TERMUX.md", "running it on Android, and what compacts"),
    ]:
        add("<tr><td><code>%s</code></td><td>%s</td></tr>" % (path, what))
    add("</table></div></div></section>")

    # ------------------------------------------------------------ footer
    add("""<footer><div class="wrap">
      <div class="cols three">
        <div><h4>The language</h4>
          <a href="docs/LANGUAGE.md">Language reference</a>
          <a href="examples/01_sphere.prism">01 · a sphere</a>
          <a href="examples/02_lods.prism">02 · level of detail</a>
          <a href="examples/03_stilllife.prism">03 · a still life</a>
          <a href="examples/04_cleanup.prism">04 · repairing a mesh</a>
          <a href="examples/05_tour.prism">05 · the whole language</a></div>
        <div><h4>The UI</h4>
          <a href="tui.html">Screens and tour</a>
          <a href="docs/TUI.md">The terminal UI</a>
          <a href="shots/03_passes.png">The pass timeline</a>
          <a href="gallery.html">The render gallery</a></div>
        <div><h4>Build &amp; verify</h4>
          <a href="native/WINDOWS.md">Windows notes</a>
          <a href="docs/TERMUX.md">Termux / Android</a>
          <a href="README.md">README</a>
          <a href="native/check.sh">check.sh</a>
          <a href="native/test/pty_smoke.py">pty_smoke.py</a>
          <a href="tools/verify_png.py">verify_png.py</a></div>
      </div>
      <p class="colophon"><span class="mark">▚</span> PRISM · MIT · the language, the optimiser,
      the rasteriser and the terminal are all in this repository.</p>
    </div></footer>""")

    # ------------------------------------------------------------------ js
    add("<script>const LOG=%s;</script>" % json_dumps([[c, t] for c, t in LOGLINES]))
    add("""<script>
(function () {
  const term = document.getElementById('term');
  const btn = document.getElementById('replay');
  if (!term) return;
  const reduce = window.matchMedia('(prefers-reduced-motion: reduce)').matches;
  let timer = null;

  function paint(rows) {
    term.innerHTML = rows.map(r =>
      "<div class='line " + r[0] + "'>" + r[1].replace(/&/g,'&amp;').replace(/</g,'&lt;') + "</div>"
    ).join('');
  }

  function run() {
    if (timer) { clearInterval(timer); timer = null; }
    paint([]);
    let i = 0;
    if (reduce) { paint(LOG); return; }
    timer = setInterval(function () {
      i++;
      paint(LOG.slice(0, i));
      if (i >= LOG.length) { clearInterval(timer); timer = null; }
    }, 130);
  }
  btn.addEventListener('click', run);
  // run it once when it scrolls into view
  const io = new IntersectionObserver(function (entries) {
    entries.forEach(function (e) { if (e.isIntersecting) { run(); io.disconnect(); } });
  }, { threshold: 0.35 });
  io.observe(term);
})();
</script>""")
    add("</body></html>")

    with open(OUT, "w", encoding="utf-8") as fh:
        fh.write("".join(parts))
    print("wrote %s  (%.0f kB)" % (OUT, os.path.getsize(OUT) / 1024))


def json_dumps(obj):
    import json
    return json.dumps(obj)


if __name__ == "__main__":
    build()
