#!/usr/bin/env python3
"""Render a PRISM cell dump (from `prism ui --dump`) into a PNG.

This is a development aid only: the shipped program has no Python dependency.
It exists so the TUI can be documented with real screenshots of its real
drawing code rather than hand-made mockups.

    ./native/prism ui --dump /tmp/f.txt --size 120x34 --tab 3 --file examples/01_sphere.prism
    python3 tools/tui_shot.py /tmp/f.txt shot.png [--scale 1] [--pad 16]
"""
import argparse
import sys

from PIL import Image, ImageDraw, ImageFont

FONT = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"
FONT_BOLD = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf"


def parse(path):
    with open(path, "rb") as fh:
        data = fh.read().decode("utf-8", "replace")
    lines = data.split("\n")
    assert lines[0].startswith("PRISMFRAME"), "not a frame dump"
    w, h = (int(v) for v in lines[1].split())
    cells = [[None] * w for _ in range(h)]
    for ln in lines[2:]:
        if not ln.startswith("r "):
            continue
        parts = ln.split(" ", 7)
        x, n, y, fg, bg, attr = (int(parts[1]), int(parts[2]), int(parts[3]),
                                 int(parts[4], 16), int(parts[5], 16), int(parts[6]))
        text = parts[7] if len(parts) > 7 else ""
        col = 0
        for ch in text:
            if x + col >= w:
                break
            cells[y][x + col] = (ch, fg, bg, attr)
            col += cell_width(ch)
        # fill any gap with spaces in the run colour
        for k in range(n):
            if cells[y][x + k] is None:
                cells[y][x + k] = (" ", fg, bg, attr)
    return w, h, cells


def cell_width(ch):
    """Mirrors cp_width() in native/tui.c: box drawing, blocks and arrows are
    one column wide; CJK and emoji are two."""
    cp = ord(ch)
    if cp < 0x80:
        return 1
    if cp < 0x1100:
        return 1
    if 0x2500 <= cp <= 0x28FF:
        return 1
    if 0x2190 <= cp <= 0x21FF:
        return 1
    if 0x2000 <= cp <= 0x27BF:
        return 1
    if 0x4E00 <= cp <= 0xA4CF:
        return 2
    if 0xAC00 <= cp <= 0xD7A3:
        return 2
    if 0xFF00 <= cp <= 0xFF60:
        return 2
    if 0x1F300 <= cp <= 0x1FAFF:
        return 2
    return 1


def rgb(v):
    return ((v >> 16) & 255, (v >> 8) & 255, v & 255)


# The 16 colours of a classic Windows console.
CONSOLE16 = [
    (12, 12, 12), (197, 15, 31), (19, 161, 14), (193, 156, 0),
    (0, 55, 218), (136, 23, 152), (58, 150, 221), (204, 204, 204),
    (118, 118, 118), (231, 72, 86), (22, 198, 12), (249, 241, 165),
    (59, 120, 255), (180, 0, 158), (97, 214, 214), (242, 242, 242),
]


def ansi16(v):
    """Mirrors prism_ansi16() in native/color.c: nearest console colour, weighted."""
    r, g, b = rgb(v)
    best, bd = 0, None
    for i, (r2, g2, b2) in enumerate(CONSOLE16):
        d = 2 * (r - r2) ** 2 + 4 * (g - g2) ** 2 + 3 * (b - b2) ** 2
        if bd is None or d < bd:
            best, bd = i, d
    return CONSOLE16[best]


def masked(v):
    """The 1.0.0 mistake: `30 + (fg & 7)` - the low three bits of a 24-bit colour."""
    r, g, b = rgb(v)
    return CONSOLE16[v & 7]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dump")
    ap.add_argument("out")
    ap.add_argument("--scale", type=int, default=1)
    ap.add_argument("--pad", type=int, default=18)
    ap.add_argument("--font-size", type=int, default=15)
    # What a 16-colour console will show.  --old16 reproduces the 1.0.0 bug
    # (`30 + (rgb & 7)`) for before/after pictures.
    ap.add_argument("--console16", action="store_true")
    ap.add_argument("--old16", action="store_true")
    args = ap.parse_args()

    w, h, cells = parse(args.dump)
    fs = args.font_size * args.scale
    font = ImageFont.truetype(FONT, fs)
    bold = ImageFont.truetype(FONT_BOLD, fs)
    cw = round(fs * 0.6022)
    lh = round(fs * 1.32)

    img = Image.new("RGB", (w * cw + args.pad * 2, h * lh + args.pad * 2), (10, 14, 20))
    d = ImageDraw.Draw(img)

    for y in range(h):
        for x in range(w):
            c = cells[y][x]
            if not c:
                continue
            ch, fg, bg, attr = c
            x0, y0 = args.pad + x * cw, args.pad + y * lh
            f, b = rgb(fg), rgb(bg)
            if args.console16:
                f, b = ansi16(fg), ansi16(bg)
            elif args.old16:
                f, b = masked(fg), masked(bg)
            if attr & 4:      # reverse
                f, b = b, f
            d.rectangle([x0, y0, x0 + cw - 1, y0 + lh - 1], fill=b)
            if ch.strip():
                d.text((x0, y0), ch, font=bold if attr & 1 else font, fill=f)
    img.save(args.out)
    print(f"wrote {args.out}  {img.size[0]}x{img.size[1]}  ({w}x{h} cells)")


if __name__ == "__main__":
    sys.exit(main())
