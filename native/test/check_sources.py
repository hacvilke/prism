#!/usr/bin/env python3
"""The Windows build scripts must compile the same sources the Makefile does.

This exists because they did not: `build.bat` and `build.ps1` both omitted
`deflate.c` and `win_key.c` for a while, which is not a subtle portability bug
but a link error — the Windows path could not produce a binary at all, and
nothing on a Linux machine noticed.  Checking four lists against each other is
cheap; checking them by eye was not reliable.

  python3 test/check_sources.py        # from native/
"""

import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
NATIVE = os.path.dirname(HERE)


def read(name):
    with open(os.path.join(NATIVE, name), encoding="utf-8") as f:
        return f.read()


C = re.compile(r"[A-Za-z0-9_]+\.c\b")


def makefile():
    text = read("Makefile")
    m = re.search(r"^SRC\s*:?=\s*(.*?)(?<!\\)$", text, re.M | re.S)
    if not m:
        raise SystemExit("check_sources: cannot find SRC in Makefile")
    # SRC continues over backslash-wrapped lines; take it up to the first line
    # that does not end in a continuation.
    out, for_ = [], text[text.index("SRC"):].splitlines()
    for line in for_:
        out.append(line)
        if not line.rstrip().endswith("\\"):
            break
    return C.findall(" ".join(out).replace("\\", " "))


def build_bat():
    src = [l for l in read("build.bat").splitlines() if l.strip().lower().startswith("set src=")]
    if not src:
        raise SystemExit("check_sources: cannot find `set SRC=` in build.bat")
    return C.findall(" ".join(src))


def build_ps1():
    text = read("build.ps1")
    m = re.search(r"\$src\s*=\s*@\((.*?)\)", text, re.S)
    if not m:
        raise SystemExit("check_sources: cannot find $src in build.ps1")
    return C.findall(m.group(1))


def windows_md():
    text = read("WINDOWS.md")
    m = re.search(r"The sources are:\s*```(.*?)```", text, re.S)
    if not m:
        raise SystemExit("check_sources: cannot find the source list in WINDOWS.md")
    return C.findall(m.group(1))


def main():
    ref = makefile()
    if not ref:
        raise SystemExit("check_sources: Makefile SRC is empty")
    fail = 0
    for name, fn in (("Makefile", makefile), ("build.bat", build_bat),
                     ("build.ps1", build_ps1), ("WINDOWS.md", windows_md)):
        got = fn()
        missing = [s for s in ref if s not in got]
        extra = [s for s in got if s not in ref]
        dupes = sorted({s for s in got if got.count(s) > 1})
        if missing or extra or dupes:
            fail = 1
            print("  %-11s %s: %d sources" % (name, "MISMATCH", len(got)))
            if missing:
                print("              missing: %s" % " ".join(missing))
            if extra:
                print("              extra:   %s" % " ".join(extra))
            if dupes:
                print("              repeated: %s" % " ".join(dupes))
        else:
            print("  %-11s ok (%d sources, same set as the Makefile)" % (name, len(got)))
    if fail:
        print("check_sources: the Windows build scripts and the Makefile disagree")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
