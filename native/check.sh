#!/bin/sh
# Sanity checks for the native build: parse every example, run it, and confirm
# the mesh numbers the documentation quotes actually come out of the pipeline.
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)
PRISM=${PRISM:-$here/prism}
[ -x "$PRISM" ] || { echo "build it first: make -C native"; exit 1; }
cd "$root" || exit 1

fail=0
note() { printf '  %-34s %s\n' "$1" "$2"; }
expect() {  # expect <haystack-file> <pattern> <label>
    if grep -q -- "$2" "$1"; then note "$3" "ok"; else note "$3" "MISSING: $2"; fail=1; fi
}

tmp=${TMPDIR:-/tmp}/prism_check.$$
mkdir -p "$tmp"

for f in examples/*.prism; do
    "$PRISM" check "$f" >"$tmp/check.txt"
    note "$(basename "$f")" "$(cat "$tmp/check.txt")"
done

echo "running the examples"
"$PRISM" run examples/04_cleanup.prism >"$tmp/04.txt"
expect "$tmp/04.txt" "weld(0.0001) -> 162 verts, dropped 14 degenerate + 11 duplicate faces" "04 weld dropped the junk"
expect "$tmp/04.txt" "flipped 284 tris" "04 orient flipped 284"
expect "$tmp/04.txt" "gem: 90 verts / 176 tris" "04 final gem is 90v/176t"
expect "$tmp/04.txt" "volume 4.047" "04 volume"

"$PRISM" run examples/02_lods.prism >"$tmp/02.txt"
expect "$tmp/02.txt" "simplify(0.03) -> 276 tris" "02 lod03 is 276 tris"
if grep -Eq "lod03 +138 +276" "$tmp/02.txt"; then note "02 stats line" "ok"; else note "02 stats line" "MISSING"; fail=1; fi

"$PRISM" run examples/01_sphere.prism >"$tmp/01.txt"
expect "$tmp/01.txt" "simplify(0.12) -> 476 tris" "01 decimated to 476"
expect "$tmp/01.txt" "render out/01_sphere.png" "01 wrote a render"

# every PNG we produced must be a real PNG with sane dimensions
for p in out/0*.png; do
    sig=$(head -c 8 "$p" | od -An -tx1 | tr -d ' \n')
    [ "$sig" = "89504e470d0a1a0a" ] || { note "$(basename "$p")" "bad signature"; fail=1; }
done
note "png signatures" "ok"

# the hand-written DEFLATE must survive a reference decoder, and must actually
# compress (it used to emit stored blocks, which made every render ~1 MB)
if command -v python3 >/dev/null 2>&1; then
    if python3 tools/verify_png.py out/0*.png >"$tmp/png.txt" 2>&1; then
        note "png inflate + crc (zlib)" "ok"
    else
        sed 's/^/    /' "$tmp/png.txt"
        note "png inflate + crc (zlib)" "FAILED"
        fail=1
    fi
    big=$(python3 - <<'PY'
import os, glob
bad = [p for p in glob.glob('out/0*.png') if os.path.getsize(p) > 400000]
print(" ".join(os.path.basename(b) for b in bad))
PY
)
    if [ -n "$big" ]; then note "png compression" "too big: $big"; fail=1; else note "png compression" "ok"; fi
else
    note "png inflate + crc" "skipped (no python3)"
fi

# The Windows key mapping is portable C: test it here, where we can run things.
if ${CC:-cc} -std=c99 -Wall -Wextra -Wno-unused-parameter -O1 \
      -o "$tmp/test_win_keys" "$here/test/test_win_keys.c" "$here/win_key.c" 2>"$tmp/wk.log"; then
    if "$tmp/test_win_keys" >"$tmp/wk.out" 2>&1; then
        note "win32 key mapping" "ok ($(tail -1 "$tmp/wk.out"))"
    else
        note "win32 key mapping" "FAILED"; cat "$tmp/wk.out"; fail=1
    fi
else
    note "win32 key mapping" "does not compile"; cat "$tmp/wk.log"; fail=1
fi

# The palette reduction is the difference between a dark UI and a teal one on a
# 16-colour console: 1.0.0 shipped `30 + (rgb & 7)`, which is not an ANSI index.
echo "checking the colour palette reduction"
if ${CC:-cc} -std=c99 -Wall -Wextra -Wno-unused-parameter -O1 -I"$here" -o "$tmp/test_color" \
      "$here/test/test_color.c" "$here/color.c" -lm 2>"$tmp/col.log"; then
    if "$tmp/test_color" >"$tmp/col.out" 2>&1; then
        note "palette reduction" "ok ($(tail -1 "$tmp/col.out"))"
    else
        note "palette reduction" "FAILED"; cat "$tmp/col.out"; fail=1
    fi
else
    note "palette reduction" "does not compile"; cat "$tmp/col.log"; fail=1
fi

# The self-update layer is what runs someone else's bytes on this machine, so
# it is tested offline: version compare, GitHub JSON scraping, the executable
# sniff that rejects an HTML error page, and the cache the TUI badge reads.
echo "checking the self-update layer"
if ${CC:-cc} -std=c99 -Wall -Wextra -Wno-unused-parameter -O1 -I"$here" \
      -o "$tmp/test_update" "$here/test/test_update.c" "$here/update.c" "$here/sha256.c" \
      2>"$tmp/up.log"; then
    if "$tmp/test_update" >"$tmp/up.out" 2>&1; then
        note "self-update" "ok ($(tail -1 "$tmp/up.out"))"
    else
        note "self-update" "FAILED"; cat "$tmp/up.out"; fail=1
    fi
else
    note "self-update" "does not compile"; cat "$tmp/up.log"; fail=1
fi

# The Windows build scripts list their sources by hand; make sure the hand
# agrees with the Makefile.  (deflate.c and win_key.c were missing from both,
# so the Windows build could not link at all.)
echo "checking the Windows build scripts against the Makefile"
if command -v python3 >/dev/null 2>&1; then
    if python3 "$here/test/check_sources.py" >"$tmp/src.out" 2>&1; then
        note "win32 sources" "ok (build.bat, build.ps1, WINDOWS.md agree)"
    else
        note "win32 sources" "MISMATCH"; cat "$tmp/src.out"; fail=1
    fi
else
    note "win32 sources" "skipped (no python3)"
fi

# The chrome must fit the terminal it is given - a phone is 40-50 columns wide,
# so a 46x22 frame is the size that matters.  No tty needed: --dump writes the
# cell buffer straight to a file.
echo "checking the layout at phone and desktop sizes"
if command -v python3 >/dev/null 2>&1; then
for sz in 46x22 80x24 132x38; do
    if "$PRISM" ui --dump "$tmp/frame_$sz.txt" --size "$sz" --tab 1 examples/01_sphere.prism \
         >/dev/null 2>&1; then
        if python3 tools/check_frame.py "$sz" "$tmp/frame_$sz.txt" >"$tmp/frame.log" 2>&1; then
            note "frame $sz fits" "ok"
        else
            note "frame $sz fits" "OVERFLOW"; cat "$tmp/frame.log"; fail=1
        fi
    else
        note "frame $sz fits" "dump failed"; fail=1
    fi
done
else
    note "layout fits" "skipped (no python3)"
fi

# What the bytes look like, not just what the cell buffer holds: the palette bug
# of 1.0.0 was invisible to every dump-based screenshot and to every CI terminal,
# so this one drives the real binary through a pty at each colour depth.
if command -v python3 >/dev/null 2>&1 && python3 -c "import pty" 2>/dev/null; then
    if python3 "$here/test/term_colors.py" >"$tmp/depth.out" 2>&1; then
        note "colour depth" "ok ($(tail -1 "$tmp/depth.out"))"
    else
        note "colour depth" "FAILED"; cat "$tmp/depth.out"; fail=1
    fi
else
    note "colour depth" "skipped (no pty here)"
fi

rm -rf "$tmp"
if [ $fail -eq 0 ]; then echo "all native checks passed"; else echo "FAILURES"; exit 1; fi
