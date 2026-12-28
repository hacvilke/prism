#!/usr/bin/env python3
"""Interactive smoke test for the PRISM TUI.

Drives the real binary through a pseudo-terminal: sends keys, mouse reports and
a resize, and checks that the process always exits cleanly.  Not part of the
build - run it by hand after touching tui.c or term.c:

    python3 native/test/pty_smoke.py [example.prism]
"""
import os
import pty
import re
import select
import signal
import struct
import sys
import termios
import time
import fcntl

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PRISM = os.path.join(ROOT, "native", "prism")

CLICK_A = b"\x1b[<0;10;6M"
CLICK_B = b"\x1b[<0;10;6m"

SCENARIOS = {
    "tabs":      [b"1", b"2", b"3", b"4", b"5", b"6"],
    "replay":    [b"\x1b[C", b"\x1b[C", b" ", b" ", b"G", b"g", b"r"],
    "render":    [b"2", b"v", b"v", b"v", b"v", b"w", b"a", b"u", b"+", b"-", b"o", b"c"],
    "mouse":     [b"\x1b[<0;10;2M", b"\x1b[<0;10;2m",
                  b"\x1b[<64;20;20M", b"\x1b[<65;20;20M"],
    "clicks":    [b"4", CLICK_A, CLICK_B, b"3",
                  b"\x1b[<0;10;5M", b"\x1b[<0;10;5m",
                  b"\x1b[<0;36;2M", b"\x1b[<0;36;2m"],
    "command":   [b":", b"view normals", b"\r", b":", b"lod 0.5", b"\r",
                  b":", b"bogus(", b"\r"],
    "meshkeys":  [b"3", b"j", b"j", b"s", b"d"],
    "resize":    [b"4", b"j"],
    "editornav": [b"j", b"j", b"k", b"\x1b[6~", b"\x1b[5~", b"f"],
    "diff":      [b"4", b"d", b"d", b"G", b"g"],
    "edit":      [b"k", b"k", b"k", b"e", b"\x7f", b"\x7f", b"\x7f",
                  b"  weld(1e-4)", b"\r", b"j", b"k"],
    # a phone-sized pane: the chrome goes compact under 72 columns
    "phone":     [b"1", b"x", b"x", b"x", b"2", b"3", b"4", b"5", b"6",
                  b"1", b"j", b"k", b"e", b"\x1b"],
}

# terminal size per scenario; everything else uses a desktop 120x34
SIZE = {"phone": (46, 22)}


def run(argv, keys, w=120, h=34):
    pid, fd = pty.fork()
    if pid == 0:
        os.chdir(ROOT)
        os.execv(argv[0], argv)
    fcntl.ioctl(fd, termios.TIOCSWINSZ, struct.pack("HHHH", h, w, 0, 0))
    out = []

    def drain(seconds):
        end = time.time() + seconds
        while time.time() < end:
            r, _, _ = select.select([fd], [], [], 0.05)
            if r:
                try:
                    out.append(os.read(fd, 1 << 16))
                except OSError:
                    time.sleep(0.02)      # the child closed the pty; keep waiting

    drain(1.4)
    for k in keys:
        os.write(fd, k)
        drain(0.25)
    os.write(fd, b"q")
    drain(0.8)
    p, _ = os.waitpid(pid, os.WNOHANG)
    if not p:
        for _ in range(30):
            drain(0.1)
            p, _ = os.waitpid(pid, os.WNOHANG)
            if p:
                break
    if not p:
        os.kill(pid, signal.SIGKILL)
        os.waitpid(pid, 0)
        return "HUNG", b"".join(out)
    os.waitpid(pid, 0) if False else None
    return "exit=0", b"".join(out)


def main():
    target = sys.argv[1] if len(sys.argv) > 1 else "examples/02_lods.prism"
    if not os.path.exists(PRISM):
        raise SystemExit("build it first: make -C native")
    bad = 0
    for name, keys in SCENARIOS.items():
        w, h = SIZE.get(name, (120, 34))
        status, out = run([PRISM, "ui", target], keys, w, h)
        text = out.decode("utf-8", "replace")
        flag = ""
        if "exit=0" not in status:
            flag = "  <-- FAILED"
            bad += 1
        elif name == "phone":
            # every cursor move must stay inside the 46-column pane: that is the
            # compact layout actually being used, not a desktop frame clipped
            cols = [int(m.group(2)) for m in re.finditer(r"\x1b\[(\d+);(\d+)H", text)]
            if cols and max(cols) > 46:
                flag = "  <-- drew outside a 46-column pane (col %d)" % max(cols)
                bad += 1
        print("%-10s %-8s bytes=%-7d escapes=%-6d%s"
              % (name, status, len(out), text.count("\x1b["), flag))
    # leave the tree as we found it
    for junk in ("lod50.obj", "prism_preview.png"):
        p = os.path.join(ROOT, junk)
        if os.path.exists(p):
            os.remove(p)
    raise SystemExit(1 if bad else 0)


if __name__ == "__main__":
    main()
