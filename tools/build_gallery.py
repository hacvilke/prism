#!/usr/bin/env python3
"""Runs every example program and writes a self-contained gallery.html.

Everything is inlined (images as data URIs, styles inline) so the page works
from a file:// URL with no network access, which is also what the sandboxed
preview needs.
"""

from __future__ import annotations

import base64
import html
import os
import re
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXAMPLES = [
    ("01_sphere.prism", "88% of a sphere is noise",
     "A 64&times;32 UV sphere is 3968 triangles of which 476 are load-bearing. "
     "The pipeline welds the coincident pole vertices, fixes winding, collapses the "
     "rest with quadric error metric decimation and raises the crease angle so the "
     "low-poly result still reads as round."),
    ("02_lods.prism", "A level-of-detail ladder",
     "One dense torus, five decimation ratios, left to right: 100%, 50%, 20%, 8%, 3%. "
     "The silhouette holds up long after the polygons are gone &mdash; that is the quadric "
     "metric doing its job, spending triangles where the surface bends."),
    ("03_stilllife.prism", "A composed scene",
     "Six placements, four materials, a point light and a shadow map. The floor is two "
     "triangles because nothing about a plane needs more; the hero sphere is decimated to "
     "15% and the torus is quantised to a 16-bit grid."),
    ("04_cleanup.prism", "Fixing a mesh you did not author",
     "Left: a 320-triangle gem exactly as an exporter emitted it &mdash; every vertex "
     "duplicated, a ninth of the faces inside out, slivers, duplicate faces and twelve "
     "orphan vertices. Right: the same file after <code>weld</code>, <code>dedupe</code>, "
     "<code>orient</code>, <code>simplify</code> and <code>smooth</code>."),
    ("05_tour.prism", "Every statement, once",
     "A tour of the whole language: <code>let</code> arithmetic, all the primitives, "
     "<code>copy</code>, <code>merge</code>, baked transforms, mirroring, two shadow-aware "
     "hoops and a placement language that reads like a sentence."),
]

TOKEN_RE = re.compile(r"""
      (?P<color>\#[0-9a-fA-F]{6}(?![0-9a-fA-F]))
    | (?P<comment>\#[^\n]*)
    | (?P<string>"[^"\n]*")
    | (?P<number>(?:\b\d+(?:\.\d+)?(?:[eE][-+]?\d+)?\b|\.\d+))
    | (?P<kw>\b(?:canvas|camera|sun|light|material|mesh|load|let|optimize|place|
                  render|stats|print|at|look|color|spec|shine|power|intensity|dir|aa|
                  bg|fov|rot|scale|shadow|noshadow)\b)
    | (?P<pass>\b(?:weld|dedupe|orient|simplify|smooth|crease|quantize|center|flip|
                     mirror|move|rotate)\b)
    | (?P<fn>\b(?:sphere|box|cube|torus|plane|cylinder|cone|obj|copy|merge|sin|cos|
                   sqrt|abs|min|max|clamp|radians|degrees|vec)\b)
    | (?P<ident>[A-Za-z_]\w*)
    | (?P<sym>[()\[\],=:+\-*/%])
    | (?P<ws>\s+)
    | (?P<other>.)
""", re.X)

CLASSES = {"comment": "c", "string": "s", "number": "n", "kw": "k", "pass": "p",
           "fn": "f", "ident": "i", "sym": "y", "other": "i"}


def highlight(source: str) -> str:
    out = []
    for m in TOKEN_RE.finditer(source):
        kind = m.lastgroup
        text = m.group()
        if kind == "color":
            out.append(f'<span class="col" style="--sw:{html.escape(text)}">{html.escape(text)}</span>')
        elif kind == "ws":
            out.append(html.escape(text))
        else:
            cls = CLASSES.get(kind, "i")
            out.append(f'<span class="{cls}">{html.escape(text)}</span>')
    return "".join(out)


def run_example(path: str) -> tuple[str, float]:
    """Run one example; return (console log, wall-clock seconds)."""
    t0 = time.time()
    proc = subprocess.run([sys.executable, "-m", "prism", "run", path],
                          cwd=ROOT, capture_output=True, text=True)
    elapsed = time.time() - t0
    if proc.returncode != 0:
        raise SystemExit(f"example failed: {path}\n{proc.stderr}")
    return proc.stdout, elapsed


def data_uri(png_path: str) -> str:
    with open(png_path, "rb") as fh:
        return "data:image/png;base64," + base64.b64encode(fh.read()).decode("ascii")


def main() -> None:
    sections = []
    totals = {"drawn": 0, "passes": 0, "seconds": 0.0, "best": 0}
    for filename, title, blurb in EXAMPLES:
        path = os.path.join("examples", filename)
        log, elapsed = run_example(path)
        source = open(os.path.join(ROOT, path), encoding="utf-8").read()
        png = re.search(r'render "([^"]+)"', source)
        image = data_uri(os.path.join(ROOT, png.group(1)))
        totals["seconds"] += elapsed

        for line in log.splitlines():
            m = re.search(r"(\d+) tri-draws", line)
            if m:
                totals["drawn"] += int(m.group(1))
            if line.strip().startswith("optimize "):
                totals["passes"] += 1
            row = re.match(r"^\w+\s+\d+\s+\d+\s+\d+\s+(\d+)%", line)
            if row:
                totals["best"] = max(totals["best"], int(row.group(1)))

        sections.append(f"""
      <section class="card">
        <div class="card-head">
          <h2>{html.escape(title)}</h2>
          <code class="file">examples/{html.escape(filename)}</code>
        </div>
        <p class="blurb">{blurb}</p>
        <figure><img alt="{html.escape(title)}" src="{image}"></figure>
        <div class="split">
          <pre class="code">{highlight(source)}</pre>
          <pre class="log">{html.escape(log.strip())}</pre>
        </div>
        <p class="meta">{elapsed:.1f}s wall clock &middot; includes Python start-up and PNG encoding</p>
      </section>""")

    page = f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>PRISM &mdash; a language that optimizes 3D objects and renders them</title>
<style>
  :root {{
    --bg:#0a0d13; --panel:#111722; --panel2:#0d131c; --line:#1e2836;
    --text:#c9d5e4; --dim:#7688a0; --accent:#3fd6b0; --accent2:#7aa2f7;
  }}
  * {{ box-sizing:border-box; }}
  body {{
    margin:0; background:var(--bg); color:var(--text);
    font:15px/1.65 ui-sans-serif,-apple-system,"Segoe UI",Roboto,Helvetica,Arial,sans-serif;
    -webkit-font-smoothing:antialiased;
  }}
  code, pre {{ font-family:ui-monospace,SFMono-Regular,"SF Mono",Menlo,Consolas,monospace; }}
  .wrap {{ max-width:1120px; margin:0 auto; padding:0 28px 96px; }}
  header {{ padding:76px 0 40px; border-bottom:1px solid var(--line); margin-bottom:46px; }}
  .eyebrow {{
    color:var(--accent); font:600 12px/1 ui-monospace,monospace;
    letter-spacing:.22em; text-transform:uppercase; margin-bottom:22px;
  }}
  h1 {{ font-size:clamp(34px,5vw,56px); line-height:1.05; margin:0 0 20px; letter-spacing:-.02em; font-weight:650; }}
  h1 em {{ font-style:normal; color:var(--accent); }}
  .lede {{ color:var(--dim); font-size:18px; max-width:62ch; margin:0; }}
  .facts {{ display:flex; flex-wrap:wrap; gap:14px; margin-top:34px; }}
  .fact {{
    background:var(--panel); border:1px solid var(--line); border-radius:11px;
    padding:13px 17px; min-width:132px;
  }}
  .fact b {{ display:block; font:650 21px/1.2 ui-monospace,monospace; color:#eaf2fb; }}
  .fact span {{ color:var(--dim); font-size:12px; letter-spacing:.04em; text-transform:uppercase; }}
  .card {{
    background:linear-gradient(180deg,var(--panel),var(--panel2));
    border:1px solid var(--line); border-radius:16px; padding:26px 26px 20px;
    margin:0 0 34px;
  }}
  .card-head {{ display:flex; align-items:baseline; justify-content:space-between; gap:18px; flex-wrap:wrap; }}
  h2 {{ font-size:23px; margin:0; letter-spacing:-.01em; font-weight:600; }}
  .file {{ color:var(--dim); font-size:12.5px; background:#0a0f17; border:1px solid var(--line);
           padding:4px 9px; border-radius:7px; }}
  .blurb {{ color:var(--dim); max-width:78ch; margin:12px 0 20px; }}
  .blurb code {{ color:var(--accent2); font-size:13.5px; }}
  figure {{ margin:0 0 20px; border-radius:11px; overflow:hidden; border:1px solid var(--line); background:#05070a; }}
  img {{ display:block; width:100%; height:auto; }}
  .split {{ display:grid; grid-template-columns:1fr 1fr; gap:16px; align-items:start; }}
  @media (max-width:900px) {{ .split {{ grid-template-columns:1fr; }} }}
  pre {{
    margin:0; padding:16px 18px; border-radius:11px; overflow:auto; font-size:12.6px;
    line-height:1.62; background:#080c12; border:1px solid var(--line); max-height:560px;
  }}
  .log {{ color:#8fa3b8; white-space:pre; }}
  .k {{ color:#7aa2f7; }} .p {{ color:#bb9af7; }} .f {{ color:#7dcfff; }}
  .n {{ color:#e0af68; }} .s {{ color:#9ece6a; }} .c {{ color:#4d5c70; font-style:italic; }}
  .i {{ color:#c9d5e4; }} .y {{ color:#7d8ea6; }}
  .col {{ border-bottom:2px solid var(--sw); padding-bottom:1px; }}
  .meta {{ color:#54657c; font-size:12px; margin:14px 0 0; }}
  footer {{ border-top:1px solid var(--line); margin-top:52px; padding-top:30px; color:var(--dim); }}
  footer h3 {{ color:var(--text); font-size:16px; margin:0 0 10px; }}
  footer pre {{ margin:14px 0; }}
  a {{ color:var(--accent2); }}
</style>
</head>
<body>
<div class="wrap">
  <header>
    <div class="eyebrow"><a href="index.html" style="color:var(--accent)">&larr; the language and the optimiser</a></div>
    <h1>PRISM optimizes 3D objects<br>and <em>renders them</em>.</h1>
    <p class="lede">Geometry in, fewer triangles out, pixels at the end.
      Every program in this gallery is a handful of lines of PRISM: build a mesh,
      run an optimisation pipeline on it, place it in a scene, render a PNG.
      There is no general-purpose language underneath it &mdash; parsing, optimisation,
      rasterisation and PNG encoding are all ~2,500 lines of Python.</p>
    <div class="facts">
      <div class="fact"><b>{totals['drawn']:,}</b><span>triangles rasterised</span></div>
      <div class="fact"><b>{totals['passes']}</b><span>optimisation passes</span></div>
      <div class="fact"><b>{totals['best']}%</b><span>best reduction</span></div>
      <div class="fact"><b>{totals['seconds']:.0f}s</b><span>to render all five</span></div>
      <div class="fact"><b>stdlib</b><span>+ numpy, no engine</span></div>
    </div>
  </header>
{''.join(sections)}
  <footer>
    <h3>Run it yourself</h3>
    <pre class="code"><span class="c"># from the project root</span>
python3 -m prism run examples/03_stilllife.prism   <span class="c"># logs every pass, then writes out/03_stilllife.png</span>
python3 -m prism check examples/03_stilllife.prism <span class="c"># parse only</span>
python3 -m prism ast examples/01_sphere.prism      <span class="c"># dump the AST</span>
python3 -m unittest discover -s tests              <span class="c"># 30 tests</span></pre>
    <p>The full language reference &mdash; grammar, statements, passes, the shading
    model, and the things the language refuses to do &mdash; lives in
    <code>docs/LANGUAGE.md</code>.</p>
  </footer>
</div>
</body>
</html>
"""
    out_path = os.path.join(ROOT, "gallery.html")
    with open(out_path, "w", encoding="utf-8") as fh:
        fh.write(page)
    size = os.path.getsize(out_path) / 1024
    print(f"wrote {out_path} ({size:.0f} kB) - {totals['drawn']} triangle draws, "
          f"{totals['passes']} passes, {totals['seconds']:.1f}s")


if __name__ == "__main__":
    main()
