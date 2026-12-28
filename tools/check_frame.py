#!/usr/bin/env python3
"""Check a `prism ui --dump` frame against its own header.

The dump is the UI's cell buffer, written as one line per run of cells:

    PRISMFRAME 1
    W H
    r x n y FG BG ATTR text      (0..7 attributes, no prefix)

`n` is the number of cells the run occupies and `x` is its column, so a run is
only legal if `x >= 0` and `x + n <= W`. That is the property the compact
(phone-sized) layout exists to keep, and it is checkable without a tty.

    python3 tools/check_frame.py 46x22 frame.txt
"""
import sys


def width(text):
    """Display columns of a run, assuming one column per non-ASCII glyph.

    Every glyph the TUI draws outside ASCII is a box-drawing / block / arrow
    character, all of which are single-width in every terminal font that has
    them. Combining marks are not used.
    """
    return len(text)


def check(path, want=None):
    with open(path, encoding="utf-8", errors="replace") as fh:
        lines = fh.read().split("\n")
    if not lines or lines[0].strip() != "PRISMFRAME 1":
        return ["%s: not a PRISM frame (bad magic)" % path]
    try:
        w, h = (int(v) for v in lines[1].split())
    except (IndexError, ValueError):
        return ["%s: no W H header" % path]
    errs = []
    if want and (w, h) != want:
        errs.append("%s: frame is %dx%d, expected %dx%d" % (path, w, h, want[0], want[1]))
    runs = 0
    for no, raw in enumerate(lines[2:], start=3):
        if not raw:
            continue
        parts = raw.split(" ", 7)
        if len(parts) < 8 or parts[0] != "r":
            errs.append("%s:%d: not a run: %r" % (path, no, raw[:40]))
            continue
        try:
            x, n, y = int(parts[1]), int(parts[2]), int(parts[3])
        except ValueError:
            errs.append("%s:%d: bad numbers: %r" % (path, no, raw[:40]))
            continue
        text = parts[7]
        runs += 1
        if x < 0 or n < 0 or y < 0 or y >= h:
            errs.append("%s:%d: run at %d,%d n=%d outside %dx%d" % (path, no, x, y, n, w, h))
        elif x + n > w:
            errs.append("%s:%d: run %d..%d overflows width %d (%r)"
                        % (path, no, x, x + n, w, text[:24]))
        if width(text) != n:
            errs.append("%s:%d: run claims %d cells but has %d columns (%r)"
                        % (path, no, n, width(text), text[:24]))
    print("%-28s %dx%d  %4d runs  ok" % (path, w, h, runs))
    return errs


def parse_size(s):
    a, _, b = s.partition("x")
    return (int(a), int(b))


def main(argv):
    if len(argv) < 2:
        raise SystemExit(__doc__)
    want = None
    args = argv[1:]
    if args and "x" in args[0] and args[0].split("x")[0].isdigit():
        want = parse_size(args[0])
        args = args[1:]
    bad = 0
    for path in args:
        errs = check(path, want)
        if errs:
            bad += 1
            for e in errs[:8]:
                print("  " + e)
    raise SystemExit(1 if bad else 0)


if __name__ == "__main__":
    main(sys.argv)
