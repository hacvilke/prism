#!/usr/bin/env python3
"""Build the GitHub Pages site into _site/.

What goes live at https://hacvilke.github.io/prism/ :

    /                     index.html   (the one-page tour)
    /tui.html             the TUI screenshots and the tour
    /gallery.html         the render gallery
    /docs/                every markdown document as a styled HTML page
    /shots/               the raw screenshots those pages refer to

The HTML pages are already self-contained (images are data URIs, CSS is inline),
so they are copied byte for byte - the only edit is that links pointing at
`docs/foo.md` are rewritten to `docs/foo.html`, because GitHub Pages serves a
`.md` file as text, not as a page.

Markdown is rendered with python-markdown and an inline stylesheet, so the
published docs need no assets and no JavaScript either.

    python3 tools/build_pages.py [--out _site]
"""

import argparse
import os
import re
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PAGES = [
    "index.html",
    "tui.html",
    "gallery.html",
]
DOCS_DIR = "docs"
SHOTS_DIR = "shots"

# The same palette the site uses, in one stylesheet, inlined into every page.
CSS = """
:root { color-scheme: dark; }
* { box-sizing: border-box; }
body {
  margin: 0 auto; padding: 3rem 1.5rem 5rem; max-width: 46rem;
  background: #0d1117; color: #c9d6e4;
  font: 16px/1.65 ui-sans-serif, -apple-system, "Segoe UI", Roboto, sans-serif;
}
a { color: #35c3a4; text-decoration: none; }
a:hover { text-decoration: underline; }
h1, h2, h3, h4 { color: #eef4fb; line-height: 1.25; margin: 2.2rem 0 .8rem; }
h1 { font-size: 2rem; margin-top: 0; letter-spacing: -.02em; }
h2 { font-size: 1.35rem; border-top: 1px solid #1e2733; padding-top: 1.6rem; }
h3 { font-size: 1.08rem; }
code, pre {
  font-family: ui-monospace, "SF Mono", Menlo, Consolas, monospace; font-size: .88em;
}
code { background: #161b22; border: 1px solid #1e2733; border-radius: 4px; padding: .1em .35em; color: #9fe8d3; }
pre {
  background: #11161d; border: 1px solid #1e2733; border-radius: 8px;
  padding: 1rem 1.1rem; overflow-x: auto; line-height: 1.5;
}
pre code { background: none; border: 0; padding: 0; color: #c9d6e4; }
table { border-collapse: collapse; width: 100%; margin: 1.2rem 0; font-size: .93rem; }
th, td { text-align: left; padding: .45rem .7rem; border-bottom: 1px solid #1e2733; }
th { color: #eef4fb; font-weight: 600; }
blockquote { margin: 1.2rem 0; padding: .2rem 1rem; border-left: 3px solid #35c3a4; color: #93a4b8; }
img { max-width: 100%; height: auto; border-radius: 8px; }
hr { border: 0; border-top: 1px solid #1e2733; margin: 2.5rem 0; }
.nav { display: flex; flex-wrap: wrap; gap: 1rem; margin-bottom: 2.5rem;
       font-size: .88rem; color: #7d8fa5; }
.nav a { color: #7d8fa5; }
.nav a:hover { color: #35c3a4; }
footer { margin-top: 3.5rem; padding-top: 1.2rem; border-top: 1px solid #1e2733;
         font-size: .82rem; color: #6c7d92; }
"""

TEMPLATE = """<!doctype html>
<html lang="en"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>{title} - PRISM</title>
<style>{css}</style>
</head><body>
<nav class="nav"><a href="/prism/">PRISM</a><a href="/prism/tui.html">Terminal UI</a>
<a href="/prism/gallery.html">Gallery</a><a href="/prism/docs/">Docs</a>
<a href="https://github.com/hacvilke/prism">GitHub</a></nav>
{body}
<footer>PRISM - one static executable, no dependencies.
<a href="https://github.com/hacvilke/prism">source</a> &middot;
<a href="https://github.com/hacvilke/prism/releases/latest">releases</a></footer>
</body></html>
"""


def doc_title(text, fallback):
    """First '# heading' in the file, else the file name."""
    for line in text.splitlines():
        if line.startswith("# "):
            return line[2:].strip()
    return fallback


# Documents that live outside docs/ but still belong on the site.
EXTRA_DOCS = {"WINDOWS.md": os.path.join("native", "WINDOWS.md")}
GH_BLOB = "https://github.com/hacvilke/prism/blob/main/"


def rewrite_md_links(html, context="root"):
    """Point links at the published pages instead of at markdown.

    GitHub Pages serves a .md file as text, so every link to one has to be
    retargeted: docs/foo.md -> docs/foo.html (from the site root) or foo.html
    (from inside /docs/), native/WINDOWS.md -> the rendered copy, and anything
    that has no published page falls back to the file on GitHub.
    """
    def one(m):
        href = m.group(1)
        if not href.endswith(".md"):
            return m.group(0)
        base = os.path.basename(href)
        if base == "README.md":
            return 'href="https://github.com/hacvilke/prism#readme"'
        if base in EXTRA_DOCS:
            return 'href="%s"' % ("WINDOWS.html" if context == "docs" else "docs/WINDOWS.html")
        if href.startswith("docs/") or "/" not in href:
            name = base[:-3] + ".html"
            return 'href="%s"' % (name if context == "docs" else "docs/" + name)
        return 'href="%s%s"' % (GH_BLOB, href)

    return re.sub(r'href="([^"]*?\.md)"', one, html)


def render_docs(out, md):
    dst_dir = os.path.join(out, DOCS_DIR)
    os.makedirs(dst_dir, exist_ok=True)
    jobs = []
    src_dir = os.path.join(ROOT, DOCS_DIR)
    for name in sorted(os.listdir(src_dir)):
        if name.endswith(".md"):
            jobs.append((os.path.join(src_dir, name), name))
    for out_name, rel in EXTRA_DOCS.items():
        path = os.path.join(ROOT, rel)
        if os.path.exists(path):
            jobs.append((path, out_name))
    pages = []
    for path, name in jobs:
        with open(path, encoding="utf-8") as fh:
            text = fh.read()
        title = doc_title(text, name[:-3])
        body = md.markdown(text, extensions=["tables", "fenced_code", "toc", "sane_lists"])
        body = rewrite_md_links(body, context="docs")
        body = retarget_other_links(body, context="docs")
        html = TEMPLATE.format(title=title, css=CSS, body=body)
        with open(os.path.join(dst_dir, name[:-3] + ".html"), "w", encoding="utf-8") as fh:
            fh.write(html)
        pages.append((name[:-3] + ".html", title))
    pages.sort()
    return pages


def docs_index(out, pages):
    items = "\n".join('<li><a href="%s">%s</a></li>' % (f, t) for f, t in pages)
    body = ("<h1>PRISM documentation</h1>\n"
            "<p>The language, the optimiser, the terminal UI, and the build notes.</p>\n"
            "<ul>\n%s\n</ul>\n"
            "<p>Everything here is also in the repository as markdown, under "
            "<code>docs/</code>.</p>" % items)
    with open(os.path.join(out, DOCS_DIR, "index.html"), "w", encoding="utf-8") as fh:
        fh.write(TEMPLATE.format(title="Documentation", css=CSS, body=body))


PUBLISHED_PAGES = {"index.html", "tui.html", "gallery.html"}


def retarget_other_links(html, context="root"):
    """Source files linked from a page (examples/*.prism, native/check.sh, ...)
    are not published, so point them at their GitHub blob instead of leaving a
    404 on the site.  Published pages, screenshots and anchors are left alone."""
    def one(m):
        href = m.group(1)
        if href.startswith(("http://", "https://", "#", "mailto:")):
            return m.group(0)
        path = href.split("#")[0]
        if not path or path.endswith((".html", ".png", ".jpg", ".svg", ".css", ".js")):
            return m.group(0)
        name = os.path.basename(path)
        if name in PUBLISHED_PAGES or path.startswith(("shots/", "docs/")):
            return m.group(0)
        return 'href="%s%s"' % (GH_BLOB, path.lstrip("./"))

    return re.sub(r'href="([^"]*?)"', one, html)


def check_links(out):
    """Every relative href in the published HTML must resolve inside _site."""
    known = set()
    for dp, _, fs in os.walk(out):
        for f in fs:
            rel = os.path.relpath(os.path.join(dp, f), out).replace(os.sep, "/")
            known.add(rel)
    bad = []
    for dp, _, fs in os.walk(out):
        for f in fs:
            if not f.endswith(".html"):
                continue
            page = os.path.relpath(os.path.join(dp, f), out).replace(os.sep, "/")
            with open(os.path.join(dp, f), encoding="utf-8", errors="replace") as fh:
                text = fh.read()
            for href in re.findall(r'href="([^"]+)"', text):
                if href.startswith(("http://", "https://", "#", "mailto:", "/")):
                    continue
                target = href.split("#")[0]
                if not target:
                    continue
                resolved = target if page == "index.html" else \
                    os.path.normpath(os.path.join(os.path.dirname(page), target))
                if resolved not in known and not resolved.startswith(".."):
                    bad.append((page, href))
    return bad


def copy_html(out):
    for name in PAGES:
        src = os.path.join(ROOT, name)
        if not os.path.exists(src):
            print("  skip %s (not present)" % name)
            continue
        with open(src, encoding="utf-8") as fh:
            text = fh.read()
        # index.html links to docs/LANGUAGE.md etc. - on Pages those are .html,
        # and links to source files are pointed at GitHub
        text = rewrite_md_links(text, context="root")
        text = retarget_other_links(text, context="root")
        with open(os.path.join(out, name), "w", encoding="utf-8") as fh:
            fh.write(text)
        print("  %-14s %6.0f kB" % (name, len(text) / 1024))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(ROOT, "_site"))
    args = ap.parse_args()
    out = args.out

    try:
        import markdown
    except ImportError:
        print("build_pages: needs python-markdown (pip install markdown)", file=sys.stderr)
        return 1

    if os.path.isdir(out):
        shutil.rmtree(out)
    os.makedirs(out, exist_ok=True)

    print("building the site into %s" % out)
    copy_html(out)

    if os.path.isdir(os.path.join(ROOT, SHOTS_DIR)):
        shutil.copytree(os.path.join(ROOT, SHOTS_DIR), os.path.join(out, SHOTS_DIR))
        print("  %-14s %6.0f kB" % (SHOTS_DIR + "/", sum(
            os.path.getsize(os.path.join(out, SHOTS_DIR, f))
            for f in os.listdir(os.path.join(out, SHOTS_DIR))) / 1024))

    pages = render_docs(out, markdown)
    docs_index(out, pages)
    print("  %-14s %d pages" % (DOCS_DIR + "/", len(pages)))

    # GitHub Pages runs Jekyll on a plain branch; with an Actions deployment it
    # does not, but the file costs nothing and stops any leftover processing.
    open(os.path.join(out, ".nojekyll"), "w").close()

    bad = check_links(out)
    if bad:
        print("broken links:")
        for page, href in bad[:20]:
            print("  %-22s %s" % (page, href))
        return 1

    total = sum(os.path.getsize(os.path.join(dp, f))
                for dp, _, fs in os.walk(out) for f in fs)
    print("done: %d files, %.1f MB" % (
        sum(len(fs) for _, _, fs in os.walk(out)), total / 1048576))
    print("live at https://hacvilke.github.io/prism/")
    return 0


if __name__ == "__main__":
    sys.exit(main())
