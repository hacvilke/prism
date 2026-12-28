# Updating PRISM

`prism update` installs the newest release from GitHub, and the terminal UI
tells you when one exists. This page is the why and the how — including what it
refuses to do.

```
prism version          # what am I running, and where is a newer one?
prism update --check   # ask GitHub; install nothing
prism update           # download and install
prism update --force   # reinstall even if this is already the newest
```

## What happens on `prism update`

1. `GET https://api.github.com/repos/hacvilke/prism/releases/latest`.
2. Read `tag_name`, find the asset for this platform
   (`prism-windows-x64.exe`, `prism-linux-x64`, `prism-linux-aarch64`, …).
3. Compare it with the version compiled into this binary
   (`#define PRISM_VERSION`, stamped by CI from the git tag). If it is not
   newer, stop.
4. Download it to `<exe>.new` **next to the current executable**.
5. Refuse it unless it looks like an executable (PE `MZ`, ELF, or Mach-O magic
   and at least 16 kB) — an HTML error page or a proxy's login page is the usual
   thing that comes back when a download goes wrong.
6. Fetch the release's `SHA256SUMS` and compare. The header check catches "not
   an executable"; the checksum catches "half an executable", which is what a
   connection that dies mid-download leaves behind. A mismatch installs nothing.
   If the release has no `SHA256SUMS` (1.0.x and older) it says so and carries
   on rather than stranding you.
7. Rename the running binary to `<exe>.old`, rename `<exe>.new` into place. If
   that second rename fails, put the old one back and report it.
8. Print the old path. The next time you run `prism` you are on the new build.

There is no point in time where a partially written file is called `prism.exe`,
and nothing outside the executable is touched: your `.prism` programs, renders,
saved `.obj` files and settings are not part of the transaction.

## How the UI tells you

The TUI does not do network I/O while it is drawing. At startup it:

* reads the cached newest tag from `~/.cache/prism/latest`
  (`%LOCALAPPDATA%\prism\latest` on Windows) — no network, microseconds;
* if that tag is newer than this build, puts `↑ 1.2.0` in the status bar and
  adds `U update` to the hint line;
* starts a **background** `prism update --check` — at most once per day, and
  never on first frame.

Pressing `U` leaves the alternate screen, installs the update with normal
terminal output, and tells you to restart. The badge arrives on the *next* start
after a check, which is the point of doing the check in the background.

| environment variable | effect |
|---|---|
| `PRISM_NO_UPDATE=1` | no update check at all, ever |
| `PRISM_AUTO_UPDATE=1` | install a newer cached release before the UI opens |
| `PRISM_RELEASES_URL=…` | use a mirror instead of the GitHub API (must be `https://`, or `http://` on loopback for a local test server) |

### What happens when GitHub will not talk

The releases API allows 60 requests an hour per address. An office, a university
or a phone network can spend that before PRISM ever runs, and then the API
answers `403` to everything. So `prism update --check` has a second road: the
plain web address `https://github.com/hacvilke/prism/releases/latest` answers
with a redirect to the current tag, is not rate limited, and needs no JSON.
The redirect names the tag; the asset name is already known for the platform;
the download then uses `releases/latest/download/<asset>`, which is the same
"always the newest build" URL that the README gives people.

    $ prism update --check
    prism 1.2.1 -> 1.2.2 is available
      download: https://github.com/hacvilke/prism/releases/latest/download/prism-linux-x64
      install:  prism update

A rate-limited check does not print "cannot reach GitHub" any more, because that
was not true and sent people looking at their wifi.
| `XDG_CACHE_HOME` / `LOCALAPPDATA` | where the cache lives (`<that>/prism/`) |

`PRISM_AUTO_UPDATE=1` skips the conversation: if a newer release is already
cached at startup, it is installed before the UI opens (still atomically, still
keeping `.old`). `PRISM_NO_UPDATE=1` turns the whole mechanism off, including the
background check.

## What it will not do

* **No auto-install behind your back.** Checking is automatic; installing is
  not, unless you asked for it with `PRISM_AUTO_UPDATE=1`.
* **No telemetry.** The only request is the public releases endpoint (and the
  asset download). Nothing about you, your machine or your files is sent.
* **No privileged writes.** It writes next to the executable, so it needs
  permission to write to the directory the executable lives in — not admin
  rights. If the binary is in `C:\Program Files`, either move it somewhere you
  own or run the update as the same user that installed it.
* **No shell injection.** Download URLs come from a network response, so they
  are validated first: `https://` only, and only
  `[A-Za-z0-9._~:/?&=%,+-#]` may appear in them. A URL containing a quote, a
  space or a semicolon is refused rather than passed to the shell.

You can check a download by hand at any time:

```
curl -fsSLO https://github.com/hacvilke/prism/releases/latest/download/SHA256SUMS
sha256sum -c SHA256SUMS
```

## If an update goes wrong

The previous binary is kept as `prism.exe.old` (or `prism.old`). Rename it back:

```
del prism.exe
ren prism.exe.old prism.exe
```

or, on Linux/Termux, `mv prism.old prism`. Nothing else was modified, so
restoring the old binary restores the old behaviour exactly.

Updates also cannot hide a bad release from you for long: CI runs the same
checks (`make check`, `build.bat check`, a pty session, the Python reference,
the self-update unit tests) before anything is attached to a release, and every
job proves the *stamped* binary runs by executing it.

## Why not an installer / package manager / updater library?

Because the whole project is one static executable with no dependencies, and the
usual contenders cost more than the feature:

* an MSI/installer adds a build system, a registry footprint and an uninstaller
  to maintain;
* Sparkle/WinSparkle/Squirrel are DLLs and frameworks that have to be signed and
  shipped;
* a package manager (scoop, winget, apt) is a fine second channel, but it can
  never be the only one for a language people download and run.

The pattern here — check a JSON endpoint, download to a temp file next to the
binary, sanity-check, rename over itself, keep the old copy — is the one ffmpeg
builds, Zig's `zigup`, Deno, Bun and ripgrep's fans use. It is small enough to
read in one sitting (`native/update.c`, ~600 lines) and it is unit-tested
(`native/test/test_update.c`) on a machine that is not Windows.
