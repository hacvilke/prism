#!/usr/bin/env python3
"""Build tui.html: the TUI screenshots with captions, self-contained.

The screenshots themselves come from tools/tui_shots.sh, which dumps frames out
of the real UI headlessly. This script only wraps them in a page with base64
data URIs so the file works offline and in a sandboxed preview.
"""
import base64
import html
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SHOTS = os.path.join(ROOT, "shots")
OUT = os.path.join(ROOT, "tui.html")

SECTIONS = [
    ("01_editor.png", "Editor",
     "The program with syntax colouring beside a live preview. Note the colour "
     "literals: <code>#35c3a4</code> is drawn as the colour it names, and the "
     "caret in the gutter follows the statement the pipeline has reached."),
    ("02_render.png", "Render",
     "The same C rasteriser that writes the PNGs, projected into block glyphs. "
     "Here 87x48 cells is a 348x192 pixel image at 3 ms a frame, which is why "
     "orbiting with the arrow keys feels immediate."),
    ("03_passes.png", "Passes, mid-replay",
     "The pipeline replaying. Passes it has not reached yet show their name only; "
     "the log underneath fills in with the real report strings and real durations; "
     "the preview is the mesh as it existed after that pass. The bar at the bottom "
     "is the timeline: scrub it with the arrow keys."),
    ("04_diff.png", "Before / after a pass",
     "<code>d</code> splits the preview into the mesh before and after the selected "
     "pass. On <code>simplify()</code> that is thousands of edge collapses per frame; "
     "on <code>smooth()</code> it is honest about changing nothing but the crease angle."),
    ("05_mesh.png", "Mesh inspector",
     "Counts, saved ratio, area, volume, unique edges, memory, bounds, a vertex-valence "
     "histogram, where the mesh was placed in the scene, the pass history that produced "
     "it, and the final geometry."),
    ("06_stats.png", "Stats",
     "Per-mesh savings, totals, the scene composition (where the triangles actually go) "
     "and per-pass timings."),
    ("07_help.png", "Help",
     "The key map lives in the program, so it cannot go out of date."),
    ("08_ascii.png", "ASCII fallback",
     "<code>PRISM_ASCII=1</code> folds every decorative glyph down to <code>+ - | #</code> "
     "and renders images one pixel per cell."),
    ("10_edit.png", "Editing a line in place",
     "Press <code>e</code> on any line and it becomes editable - arrows move the caret, "
     "enter re-parses and re-runs the whole program. Changing "
     "<code>simplify(0.12)</code> to <code>simplify(0.5)</code> and hitting enter takes the "
     "sphere from 476 to 1,984 triangles, with the timeline, log and render all rebuilt."),
    ("11_phone.png", "Termux, 46x22",
     "A phone-sized pane - the size Termux actually gives you - and the layout "
     "that matters there: <b>code on the left, the render on the right</b>. The "
     "editor split survives down to 44 columns, the render pane drops its legend "
     "to spend every row on pixels, and the chrome goes compact (only the current "
     "tab keeps its name, the path becomes a basename, the log shrinks to four "
     "rows). <code>x</code> cycles auto / code only / code + render. Same binary, "
     "same sources, no Android-specific code."),
    ("09_small.png", "80x24",
     "The layout at the smallest size worth supporting: the editor column narrows, the "
     "log shrinks to two rows, and the render pane keeps as much space as it can."),
]

CSS = """
:root { color-scheme: dark; }
* { box-sizing: border-box; }
.crumbs { display: flex; gap: 18px; flex-wrap: wrap; margin: 0 0 26px; }
.crumbs a { color: #3fd0ad; font-size: 13px; }
body { margin: 0; background: #080b10; color: #c9d6e4;
  font: 15px/1.6 ui-sans-serif, -apple-system, "Segoe UI", Roboto, sans-serif; }
header { padding: 56px 32px 24px; max-width: 1180px; margin: 0 auto; }
h1 { font-size: 40px; margin: 0 0 8px; letter-spacing: -0.5px; }
h1 .mark { color: #3fd0ad; }
.sub { color: #74869c; font-size: 18px; margin: 0 0 4px; }
.tag { display: inline-block; border: 1px solid #22303f; color: #3fd0ad;
  border-radius: 999px; padding: 2px 10px; font-size: 12px; margin-right: 6px;
  text-transform: uppercase; letter-spacing: 0.08em; }
main { max-width: 1180px; margin: 0 auto; padding: 0 32px 80px; }
figure { margin: 40px 0 0; }
figure img { width: 100%; display: block; border-radius: 10px;
  border: 1px solid #1c2836; box-shadow: 0 16px 40px rgba(0,0,0,0.45); }
figcaption { margin-top: 12px; color: #8b9db2; font-size: 14.5px; }
figcaption b { color: #e6edf5; display: block; margin-bottom: 2px;
  font-size: 15.5px; letter-spacing: 0.01em; }
code { background: #101821; border: 1px solid #1c2836; border-radius: 4px;
  padding: 1px 5px; font-size: 13px; color: #9fd6c8; }
footer { max-width: 1180px; margin: 0 auto; padding: 0 32px 64px; color: #55677c;
  font-size: 13.5px; border-top: 1px solid #141d27; padding-top: 20px; }
.kv { display: flex; gap: 28px; flex-wrap: wrap; margin-top: 22px; }
.kv div { font-size: 13px; color: #74869c; }
.kv b { display: block; font-size: 22px; color: #c9d6e4; font-weight: 600; }
"""


def data_uri(path):
    with open(path, "rb") as fh:
        return "data:image/png;base64," + base64.b64encode(fh.read()).decode()


def main():
    parts = [
        "<!doctype html><html lang='en'><head><meta charset='utf-8'>",
        "<meta name='viewport' content='width=device-width, initial-scale=1'>",
        "<title>PRISM — the terminal UI</title><style>", CSS, "</style></head><body>",
        "<header>",
        "<p class='crumbs'><a href='index.html'>← the language and the optimiser</a>"
        "<a href='gallery.html'>the render gallery →</a></p>",
        "<h1><span class='mark'>▚</span> PRISM <span style='color:#74869c'>/ terminal UI</span></h1>",
        "<p class='sub'>A native front end for a language that optimises 3D objects "
        "and renders them. No curses, no Python: its own console layer, its own "
        "rasteriser, its own screenshots.</p>",
        "<div class='kv'>",
        "<div><b>7,500</b>lines of C99</div>",
        "<div><b>0</b>dependencies</div>",
        "<div><b>2</b>console backends (Win32, termios)</div>",
        "<div><b>6</b>views</div>",
        "<div><b>0.8/255</b>mean difference from the Python renderer</div>",
        "</div></header><main>",
    ]
    for name, title, caption in SECTIONS:
        path = os.path.join(SHOTS, name)
        if not os.path.exists(path):
            raise SystemExit("missing screenshot " + path + " (run tools/tui_shots.sh)")
        parts.append("<figure><img alt='%s' src='%s'><figcaption><b>%s</b>%s</figcaption></figure>"
                     % (html.escape(title), data_uri(path), html.escape(title), caption))
    parts.append("</main><footer>Every screenshot here is a real frame: "
                 "<code>prism ui --dump frame.txt --size WxH --tab N</code> writes the UI's "
                 "own cell buffer, and a small PIL script rasterises it. "
                 "The program does not depend on Python at runtime.</footer></body></html>")

    with open(OUT, "w", encoding="utf-8") as fh:
        fh.write("".join(parts))
    print("wrote %s  (%.0f kB)" % (OUT, os.path.getsize(OUT) / 1024))


if __name__ == "__main__":
    main()
