#!/usr/bin/env python3
"""Checks the *escape codes* the UI emits at each colour depth.

This is the test that 1.0.0 needed.  The bug was in the 16-colour branch of
tui.c's term_sgr(): it wrote `30 + (fg & 7)`, taking the low three bits of a
24-bit colour as an ANSI index, so a dark navy background came out blue and a
real Windows console was painted teal with rainbow noise in the render pane.

Everything else missed it: screenshots are generated from the cell-buffer dump,
which stores RGB and never reaches the palette code, and every terminal in CI
advertises 256 colours or truecolor, so the 16-colour path never ran.

So: run the real binary through a pty with each environment, and inspect the
SGR sequences it actually writes.

    python3 native/test/term_colors.py
"""
import os
import pty
import re
import select
import struct
import sys
import termios
import time
import fcntl

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PRISM = os.path.join(ROOT, "native", "prism")
EXAMPLE = os.path.join(ROOT, "examples", "01_sphere.prism")


def capture(env_extra, keys=b"2q", seconds=1.2, w=100, h=30):
    """Runs the UI in a pty with a controlled environment, returns the bytes."""
    env = {k: v for k, v in os.environ.items()
           if k not in ("COLORTERM", "TERM", "WT_SESSION", "TERM_PROGRAM", "NO_COLOR")}
    env.update(env_extra)
    env.setdefault("TERM", "xterm")
    pid, fd = pty.fork()
    if pid == 0:
        os.chdir(ROOT)
        os.environ.clear()
        os.environ.update(env)
        os.execv(PRISM, [PRISM, "ui", EXAMPLE])
    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", h, w, 0, 0))
    out = []
    deadline = time.time() + seconds
    sent = False
    while time.time() < deadline:
        r, _, _ = select.select([fd], [], [], 0.1)
        if r:
            try:
                chunk = os.read(fd, 65536)
            except OSError:
                break
            if not chunk:
                break
            out.append(chunk)
        elif not sent:
            os.write(fd, keys)
            sent = True
    try:
        os.write(fd, b"q")
        time.sleep(0.2)
    except OSError:
        pass
    try:
        os.close(fd)
    except OSError:
        pass
    try:
        os.kill(pid, 9)
    except ProcessLookupError:
        pass
    os.waitpid(pid, 0)
    return b"".join(out)


def sgr_codes(data):
    return [m.group(1).decode() for m in re.finditer(rb"\x1b\[([0-9;]*)m", data)]


def parse_colors(codes):
    """Walks the SGR sequences and returns (fg_draws, bg_draws).

    Each draw is ('a', n) for an ANSI code n (0-15), ('i', n) for an index into
    the xterm-256 palette, or ('t', r, g, b).  Only the last foreground and last
    background in one SGR string count, which is what a terminal does.
    """
    fg, bg = [], []
    for c in codes:
        parts = [int(x) for x in c.split(";") if x != ""]
        f = b = None
        i = 0
        while i < len(parts):
            p = parts[i]
            if p == 38 and i + 1 < len(parts):
                if parts[i + 1] == 2 and i + 4 < len(parts):
                    f = ("t", parts[i + 2], parts[i + 3], parts[i + 4]); i += 5; continue
                if parts[i + 1] == 5 and i + 2 < len(parts):
                    f = ("i", parts[i + 2]); i += 3; continue
                i += 2; continue
            if p == 48 and i + 1 < len(parts):
                if parts[i + 1] == 2 and i + 4 < len(parts):
                    b = ("t", parts[i + 2], parts[i + 3], parts[i + 4]); i += 5; continue
                if parts[i + 1] == 5 and i + 2 < len(parts):
                    b = ("i", parts[i + 2]); i += 3; continue
                i += 2; continue
            if 30 <= p <= 37:   f = ("a", p - 30)
            elif 90 <= p <= 97: f = ("a", p - 90 + 8)
            elif 40 <= p <= 47: b = ("a", p - 40)
            elif 100 <= p <= 107: b = ("a", p - 100 + 8)
            i += 1
        if f: fg.append(f)
        if b: bg.append(b)
    return fg, bg


def most_common(seq):
    from collections import Counter
    return Counter(seq).most_common(1)[0][0] if seq else None


# The xterm palette entries a dark UI is allowed to land on: black, the system
# black, and the dark end of the grey ramp.
DARK_INDEX = {0, 16, 232, 233, 234, 235, 236, 237, 238}


def main():
    if not os.path.exists(PRISM):
        print("build it first: make -C native")
        return 1

    checks, failed = 0, 0

    def ck(cond, what):
        nonlocal checks, failed
        checks += 1
        if not cond:
            failed += 1
            print("  FAIL", what)

    # ---- truecolor: what every modern terminal gets
    data = capture({"COLORTERM": "truecolor", "TERM": "xterm-256color"})
    codes = sgr_codes(data)
    ck(len(data) > 1000, "truecolor run produced output")
    ck(any(c.startswith("38;2;") for c in codes), "COLORTERM=truecolor emits 38;2;r;g;b")
    ck(any(c.startswith("48;2;") for c in codes), "COLORTERM=truecolor emits 48;2;r;g;b")

    # ---- Windows Terminal, identified by WT_SESSION only
    data_wt = capture({"WT_SESSION": "0000", "TERM": "xterm"})
    ck(any(c.startswith("38;2;") for c in sgr_codes(data_wt)),
       "WT_SESSION alone is enough for truecolor")

    # ---- xterm-256
    data = capture({"TERM": "xterm-256color"})
    codes = sgr_codes(data)
    ck(len(data) > 1000, "256-colour run produced output")
    ck(any(c.startswith("38;5;") for c in codes), "TERM=xterm-256color emits 38;5;n")
    ck(not any(c.startswith("38;2;") for c in codes), "  ... and no truecolor sequences")
    # indices must be palette entries, and the app background must stay dark.
    # 1.0.0 used no 38;5; at all here - it wrote 30+n on every depth - so this
    # is also the check that fails when the depth-2 path is skipped.
    fg256, bg256 = parse_colors(codes)
    ck(all(d[0] == "i" and 0 <= d[1] <= 255 for d in fg256), "256-colour foregrounds are indices")
    ck(all(d[0] == "i" and 0 <= d[1] <= 255 for d in bg256), "256-colour backgrounds are indices")
    ck(most_common(bg256)[1] in DARK_INDEX,
       "the dominant 256-colour background is dark (got %r)" % (most_common(bg256),))

    # ---- 16 colours: the case a plain Windows console is in
    data = capture({"TERM": "xterm"})
    codes = sgr_codes(data)
    ck(len(data) > 1000, "16-colour run produced output")
    ck(not any(c.startswith(("38;2;", "38;5;")) for c in codes),
       "no 24-bit or 256-colour sequence is emitted to a 16-colour terminal")
    simple = [c for c in codes if re.fullmatch(r"\d+(;\d+)?", c or "")]
    fg = [c for c in simple if any(p in c.split(";") for p in
                                   [str(n) for n in list(range(30, 38)) + list(range(90, 98))])]
    ck(len(fg) > 0, "the 16-colour output sets foreground colours at all")
    bg = [c for c in simple if any(p in c.split(";") for p in
                                   [str(n) for n in list(range(40, 48)) + list(range(100, 108))])]
    ck(len(bg) > 0, "the 16-colour output sets background colours at all")

    # THE regression check.  The UI's background is #0a0e14, which is as close to
    # black as a colour gets, so in a 16-colour palette it must come out black.
    # The 1.0.0 formula computed 0x14 & 7 == 4 and painted it blue; the panel
    # background came out green (42) and the log's came out cyan (46) - the teal
    # screen in the photo.
    fg16, bg16 = parse_colors(codes)
    ck(all(d[0] == "a" for d in fg16 + bg16), "16-colour output uses only ANSI codes")
    ck(most_common(bg16) == ("a", 0),
       "the dominant 16-colour background is black (got %r)" % (most_common(bg16),))
    ck(most_common(fg16)[1] in (7, 15),
       "the dominant 16-colour foreground is light grey (got %r)" % (most_common(fg16),))
    ck(("a", 15) != most_common(bg16), "the background is not white")

    # truecolor: the background it asks for must actually be dark
    fg3, bg3 = parse_colors(sgr_codes(capture({"COLORTERM": "truecolor"})))
    tbg = [d for d in bg3 if d[0] == "t"]
    ck(len(tbg) > 0, "truecolor run sets 48;2 backgrounds")
    if tbg:
        r, g, b = most_common(tbg)[1:]
        ck(max(r, g, b) < 64, "the dominant truecolor background is dark (got %d,%d,%d)"
           % (r, g, b))

    print("colour depth tests: %d checks, %d failed" % (checks, failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
