# PRISM on Termux (Android)

PRISM runs on a phone. There is nothing to port: the console layer is its own
(`native/term.c`), so where ncurses would need a Termux package there is nothing
to link against — `termios` raw mode, `poll()` on stdin and `ioctl(TIOCGWINSZ)`
are the whole interface to the terminal, and Android has all three.

Let me get the honest part out of the way first, because it decides how much you
should trust the rest: **the Android binaries here are cross-compiled and
type-checked, not run on a physical device.** `make -C native android` builds
`arm64-v8a`, `armeabi-v7a` and `x86_64` with the NDK (r27c, API 24) — clean,
warning-free, linking only `libc`, `libm` and `libdl` — and the interactive test
suite runs the same POSIX code paths on the host, including a 46×22 "phone"
scenario. Nobody has held the phone.

## Getting the files onto the phone

Termux from F-Droid (or the GitHub releases — **not** the Play Store build,
which is years out of date).

If the repository is hosted somewhere, `pkg install git` and clone it. If not,
`prism-termux.tar.gz` (about 150 kB: sources, docs and examples — the Android
binaries are downloaded from the latest release when you ask for them, so they
are not in the tarball)
downloads from this workspace and drags into Termux in two commands:

```bash
termux-setup-storage            # once, to reach the phone's Downloads folder
cd ~ && tar xzf ~/storage/downloads/prism-termux.tar.gz
```

That gives you `~/prism/` with `install.sh`, `native/`, `examples/`, `docs/`.

You do not have to compile at all. `--prebuilt` downloads the newest Android
build straight from the release page — a plain redirect URL, so it works on a
phone with no git, no API token and no rate limit — checks the ELF header, and
installs it:

```bash
bash install.sh --prebuilt
```

If the download fails it falls back to the copy in `prebuilt/` when there is
one, and tells you to build from source when there is not. Once installed,
`prism update` keeps it current the same way it does on Windows and Linux.
Keep it under `$HOME` — `/sdcard` is not writable in the way a normal Linux
program expects.

## Install: one command

Then, in the checkout:

```bash
cd ~/prism
bash install.sh                 # or: make install
bash install.sh --extra-keys    # also give the keyboard an Esc, Ctrl and arrows
```

`install.sh` does the whole thing:

1. detects Termux and finds a compiler — installing `clang` and `make` from the
   Termux repos if there is none (skip with `--no-deps`)
2. builds `native/` and tells you if the compiler emitted any warnings
3. proves it works: parses `examples/01_sphere.prism`, then dumps a UI frame at
   **your** terminal size (`stty size`) and checks the frame header
4. writes `$PREFIX/bin/prism`, a two-line launcher pointing at this checkout, so
   `prism ui examples/03_stilllife.prism` works from any directory

It never uses `sudo`, is safe to re-run, keeps a `prism` that is not ours as
`prism.bak`, and `--uninstall` removes the launcher again. Other flags:
`--prefix DIR`, `--name NAME`, `--no-build`, `--extra-keys`, `-q`.

`--extra-keys` appends one marked `extra-keys` line to
`~/.termux/termux.properties` and reloads the settings; nothing else in that
file is touched.

## Or by hand

No ncurses, no readline, no termcap, no Python unless you also want the
reference implementation.

```bash
pkg install clang make
cd ~/prism/native
make                            # picks clang automatically; there is no `cc`
./prism run ../examples/01_sphere.prism
./prism ui   ../examples/03_stilllife.prism
```

`make` works because the Makefile asks the machine what it has:

```make
ifeq ($(origin CC),default)
  CC := $(shell command -v cc >/dev/null 2>&1 && echo cc || echo clang)
endif
```

On a desktop that resolves to `cc`; on Termux, to `clang`. `make check` runs
`check.sh` through `bash` for the same reason — its `#!/bin/sh` line is the
POSIX path and Termux keeps its shell in `$PREFIX/bin`, so run it as
`make check` (or `bash check.sh`) rather than executing the script directly.

The renders land in `out/` inside the repo, written by PRISM's own PNG encoder
(its own DEFLATE too), typically 60–140 kB per image.

## Keys on a phone

The TUI installs its own key handling, so nothing here depends on the on-screen
keyboard having a Ctrl key:

| what you want | how |
|---|---|
| everything | Termux's extra-keys row (`ESC`, `TAB`, arrows, `/`, `-`) |
| Ctrl-C | Volume-Up + `C` (Termux sends it as a keystroke; PRISM treats it as `esc`, not as a signal) |
| Esc | add `ESC` to the extra-keys row in `~/.termux/termux.properties` |
| orbiting the render | touch-drag, if `mouse` is on — a drag is reported as a mouse event |
| one pane instead of two | `x` on the editor tab |

`~/.termux/termux.properties`:

```
extra-keys = [['ESC','/','-','HOME','UP','END','PGUP'],['TAB','CTRL','ALT','LEFT','DOWN','RIGHT','PGDN']]
```

Run `termux-reload-settings` afterwards.

## The layout on a phone: code left, render right

The editor tab is a split view at every size — **source on the left, the render
it produces on the right** — and that split survives down to 44 columns, so on a
phone you edit and watch the picture at once. Below 92 columns it becomes
54/46 instead of 62/38, the scene-facts panel is dropped, the render pane loses
its legend line, and under 40 usable columns the gutter gives up its line
numbers. `x` cycles **auto → code only → code + render** if you would rather
have one pane or the other.

Everything else follows the same rule — only the chrome changes. Below 72
columns the UI switches to a compact form (`compact_ui()` in `native/tui.c`):

- **tabs** — only the current tab keeps its name: `1 2 3 [4 Passes] 5 6`
- **title bar** — `PRISM │ 01_sphere.prism` instead of the full path
- **status bar** — one short line of keys, then `46x22`; no fps counter
- **source gutter** — line numbers step aside under ~40 usable columns
- **inspector** — the valence histogram becomes one line of numbers when there
  is no vertical room for bars
- **render legend** — the long key hint collapses to `←→ orbit  +- zoom  v view`

Under 32×9 the UI stops pretending and says what it needs:

```
        need 32x9, have 24x8
```

The six views, the replay, the editor (`e` + enter re-runs the program), the
command line (`:`) and the mouse are unchanged — they are the same code.

## Fonts and colour

Termux's default font has `▀ ▄ █ ─ │ ┌` and the U+2580 block family, so images
render at two pixels per cell. If your font does not:

```bash
PRISM_ASCII=1 ./prism ui ../examples/01_sphere.prism
```

which folds every glyph to `+ - | #` and draws images one pixel per cell.
Termux reports `TERM=xterm-256color` and `COLORTERM=truecolor`, so PRISM picks
24-bit colour; `NO_COLOR=1` turns colour off entirely.

## Renders on a phone-sized canvas

The example canvases are desktop-sized (640×360 to 800×420). If you are editing
on the phone, drop the canvas in the first line and the rasters follow:

```prism
canvas 400 220 aa 2 bg #10141c     # 640x360 -> 400x220 is ~2.5x less work
```

Two pixels per cell means the render pane is worth more on a phone than a big
PNG anyway — `c` writes the current frame to `prism_preview.png`.

## The Python reference (optional)

```bash
pkg install python python-numpy
cd ~/prism
python3 -m prism run examples/01_sphere.prism
python3 -m unittest discover -s tests      # 30 tests
```

The C binary is the one to use; the Python one is the oracle the tests compare
against.

## When something is wrong

| symptom | cause |
|---|---|
| `cc: not found` | `pkg install clang` (or run `make CC=clang`) |
| `sh: not found` from `make check` | use `make check SH=bash`; the Makefile detects bash when it can |
| every glyph is a box | font lacks the block characters — `PRISM_ASCII=1` |
| `cannot write out/01_sphere.png` | you are not in a writable directory; stay under `$HOME` |
| UI looks cramped | rotate to landscape, or shrink the font in Termux (`pinch`) |
| it exits immediately with "needs an interactive console" | you are piping it, not running it in the terminal |

## If `pkg` itself is broken

Two failures that have nothing to do with PRISM, both seen in the wild:

```
No mirror or mirror group selected. You might want to select one by running 'termux-change-repo'
CANNOT LINK EXECUTABLE "curl": cannot locate symbol "SSL_set_quic_tls_early_data_enabled"
  referenced by "/data/data/com.termux/files/usr/lib/libcurl.so"
```

The second one is a half-upgraded Termux: `libcurl` was built against a newer
OpenSSL than the one installed. `pkg` uses `curl` to choose a mirror, so a broken
`curl` breaks `pkg` — but **`apt` does not use curl**, so fix it with apt
directly:

```bash
termux-change-repo          # pick a mirror group; space selects, enter confirms
apt update
apt full-upgrade            # resolves the libcurl/openssl symbol mismatch
apt install -y clang make
```

If `termux-change-repo` is missing, point apt at a mirror by hand:

```bash
echo "deb https://packages-cf.termux.dev/apt/termux-main stable main" \
  > "$PREFIX/etc/apt/sources.list"
apt update && apt install -y clang make
```

`install.sh` does this itself: it tries `apt-get` first and falls back to `pkg`,
and if both fail it prints the matching fix (mirror, half-upgrade, stale index)
instead of a wall of apt output. It then falls back to the prebuilt binary, if
one matches your CPU.

### The prebuilt escape hatch

`prebuilt/` holds `prism-aarch64`, `prism-armv7` and `prism-x86_64`, built from
these same sources with NDK r27c for Android API 24. If you cannot install a
compiler at all:

```bash
cp ~/storage/downloads/prism-aarch64 ~/    # /sdcard is noexec: copy first
chmod +x ~/prism-aarch64
~/prism-aarch64 ui examples/03_stilllife.prism
```

`bash install.sh --prebuilt` does the copies, the check and the launcher for you.
These are convenience builds: compiled and linked here, **never run on a physical
device** — building on the phone is the path that gets tested.

### Getting the file onto the phone

`termux-setup-storage` asks *"rebuild its structure from scratch? (y/n)"* when
`~/storage` already exists. Answer `y` and press enter, then run the next command
as its own line — pasting a command as the answer aborts the setup and leaves the
tarball unextracted, which is what makes `cd prism` say "No such file or
directory". After that:

```bash
ls ~/storage/downloads/prism-termux.tar.gz || echo "download it again from the browser"
cd ~ && tar xzf ~/storage/downloads/prism-termux.tar.gz
cd ~/prism && bash install.sh
```

## What was verified, and how

```
$ ANDROID_NDK_HOME=~/android-ndk-r27c make -C native android
  android aarch64-linux-android      ok
  android armv7a-linux-androideabi   ok
  android x86_64-linux-android       ok
prism-aarch64-linux-android: ELF 64-bit LSB pie executable, ARM aarch64,
  version 1 (SYSV), dynamically linked, interpreter /system/bin/linker64,
  for Android 24, built by NDK r27c
```

- `readelf -d` on the arm64 binary: `NEEDED libm.so, libdl.so, libc.so` — no
  other shared libraries, no ncurses, no NDK runtime.
- `llvm-nm -u`: only `malloc`, `poll`, `ioctl`, `read`, `write`, `tcgetattr`,
  `nanosleep`, `printf` — plain libc.
- `native/test/pty_smoke.py` includes a `phone` scenario that runs the real UI
  through a pty at **46×22** and asserts every cursor move stays inside 46
  columns, i.e. the compact layout is really being drawn.
- `native/check.sh` (parse, run, optimise, PNG inflate) runs on the host with
  the same sources, and now also dumps a frame at **46x22, 80x24 and 132x38**
  and refuses to pass if any run of cells falls outside the frame
  (`tools/check_frame.py`). That is where a phone layout regresses first.

If you build it on the phone and something misbehaves, the useful artefact is
the frame dump — it needs no tty and no special permissions:

```bash
./prism ui --dump frame.txt --size 46x22 --tab 3 ../examples/01_sphere.prism
head -3 frame.txt        # PRISMFRAME 1 / 46 22 / first run
```
