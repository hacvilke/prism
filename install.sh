#!/usr/bin/env bash
# PRISM installer - Termux, Linux, macOS. One command.
#
#   bash install.sh                 build ./native and put `prism` on PATH
#   bash install.sh --extra-keys    also add Termux extra keys (Esc, Ctrl, ...)
#   bash install.sh --prebuilt      skip the build, download the release binary
#   bash install.sh --uninstall     remove the `prism` launcher again
#
# Everything it touches: the native build tree, and one small launcher script in
# <prefix>/bin. No sudo, no package manager changes unless a compiler is missing.
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
name=prism
prefix=""
do_deps=yes
do_keys=no
do_build=auto          # auto | yes | no
want_prebuilt=auto     # auto | yes | no
uninstall=no
quiet=no
dep_log=${TMPDIR:-/tmp}/prism-install-deps.log

# ---------------------------------------------------------------- arguments
while [ $# -gt 0 ]; do
    case $1 in
    --prefix)     prefix=${2:-}; shift 2 ;;
    --prefix=*)   prefix=${1#*=}; shift ;;
    --name)       name=${2:-}; shift 2 ;;
    --name=*)     name=${1#*=}; shift ;;
    --no-deps)    do_deps=no; shift ;;
    --deps)       do_deps=yes; shift ;;
    --prebuilt)   want_prebuilt=yes; do_build=no; shift ;;
    --source)     want_prebuilt=no; do_build=yes; shift ;;
    --extra-keys) do_keys=yes; shift ;;
    --no-build)   do_build=no; shift ;;
    --uninstall)  uninstall=yes; shift ;;
    -q|--quiet)   quiet=yes; shift ;;
    -h|--help)    sed -n '2,10p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "install.sh: unknown option $1 (try --help)" >&2; exit 2 ;;
    esac
done

say()  { [ "$quiet" = yes ] || printf '%s\n' "$*"; }
step() { [ "$quiet" = yes ] || printf '\n\033[1m%s\033[0m\n' "$*"; }
warn() { printf 'install.sh: %s\n' "$*" >&2; }

# ------------------------------------------------------------------ platform
termux=no
if [ -n "${TERMUX_VERSION:-}" ] || [ -d /data/data/com.termux/files/usr ] ||
   case "${PREFIX:-}" in *com.termux*) true ;; *) false ;; esac; then
    termux=yes
fi

if [ -z "$prefix" ]; then
    if [ -n "${PREFIX:-}" ]; then prefix=$PREFIX
    else prefix=$HOME/.local
    fi
fi
bindir=$prefix/bin
launcher=$bindir/$name
marker="# PRISM launcher (install.sh)"

# ---------------------------------------------------------------- uninstall
if [ "$uninstall" = yes ]; then
    if [ -f "$launcher" ] && grep -qF "$marker" "$launcher"; then
        rm -f "$launcher"
        say "removed $launcher"
    else
        say "nothing to remove at $launcher"
    fi
    exit 0
fi

step "PRISM installer"
say "  repo      $here"
say "  platform  $([ "$termux" = yes ] && echo Termux || echo "$(uname -s)")"
say "  arch      $(uname -m)"
say "  prefix    $prefix"

# ------------------------------------------------------------- prebuilt bits
prebuilt_for_arch() {
    case "$(uname -m)" in
    aarch64|arm64)        echo "$here/prebuilt/prism-aarch64" ;;
    armv7l|armv8l|arm)    echo "$here/prebuilt/prism-armv7" ;;
    x86_64|amd64)         echo "$here/prebuilt/prism-x86_64" ;;
    *)                    echo "" ;;
    esac
}

# The release asset for this phone, by the same name the release workflow
# uploads.  `releases/latest/download/<file>` is a plain redirect to the newest
# release: no API call, so no rate limit, and it always means "latest".
release_asset() {
    case "$(uname -m)" in
    aarch64|arm64)     echo "prism-android-aarch64" ;;
    armv7l|armv8l|arm) echo "prism-android-armv7" ;;
    x86_64|amd64)      echo "prism-android-x86_64" ;;
    *)                 echo "" ;;
    esac
}

# Downloads this platform's asset into $1.  Returns non-zero and leaves nothing
# behind on failure, so every caller can fall back to the next best thing.
github_prebuilt() {
    asset=$(release_asset)
    [ -n "$asset" ] || return 1
    url="https://github.com/hacvilke/prism/releases/latest/download/$asset"
    say "  downloading $asset"
    for dl in curl wget; do
        command -v "$dl" >/dev/null 2>&1 || continue
        if [ "$dl" = curl ]; then
            curl -fsSL --max-time 120 -o "$1" "$url" >/dev/null 2>&1 || { rm -f "$1"; continue; }
        else
            wget -q -O "$1" "$url" >/dev/null 2>&1 || { rm -f "$1"; continue; }
        fi
        # an error page is not a binary: check the ELF magic before trusting it
        if [ -s "$1" ] && [ "$(head -c 4 "$1" | od -An -tx1 | tr -d ' \n')" = "7f454c46" ]; then
            chmod +x "$1"
            return 0
        fi
        rm -f "$1"
    done
    return 1
}

# Termux package installs. `pkg` shells out to curl to pick a mirror, so a
# half-upgraded Termux (broken libcurl) breaks `pkg` while `apt` still works -
# so try apt first and fall back to pkg.
termux_install() {
    : >"$dep_log"
    if command -v apt-get >/dev/null 2>&1; then
        say "  apt-get update"
        apt-get update >>"$dep_log" 2>&1 || true
        say "  apt-get install $*"
        if apt-get install -y "$@" >>"$dep_log" 2>&1; then return 0; fi
    fi
    if command -v pkg >/dev/null 2>&1; then
        say "  pkg install $*"
        if pkg install -y "$@" >>"$dep_log" 2>&1; then return 0; fi
    fi
    return 1
}

# Turn a failed package install into the exact next command.
diagnose_deps() {
    warn "could not install $* from the Termux repos. Last lines:"
    tail -6 "$dep_log" >&2 || true
    printf '\n' >&2
    if grep -qi "no mirror or mirror group" "$dep_log" 2>/dev/null; then
        warn "Termux has no repository mirror selected. Run:"
        printf '    termux-change-repo        # pick a mirror group, then Mirror by group\n' >&2
        printf '    apt update && apt full-upgrade\n\n' >&2
    fi
    if grep -qi "cannot link executable" "$dep_log" 2>/dev/null; then
        warn "Your Termux is half-upgraded (a library and a tool disagree about"
        warn "symbols - usually libcurl vs openssl). Fix the system first:"
        printf '    apt update && apt full-upgrade   # or: pkg upgrade\n\n' >&2
    fi
    if grep -qi "unable to locate package" "$dep_log" 2>/dev/null; then
        warn "The package list is stale or the mirror is wrong:"
        printf '    termux-change-repo && apt update\n\n' >&2
    fi
    warn "You can also skip compiling entirely:"
    warn "    bash install.sh --prebuilt      (uses prebuilt/ if your CPU matches)"
}

# --------------------------------------------------------------- toolchain
step "1. toolchain"
cc_bin=""
for c in cc clang gcc; do
    if command -v "$c" >/dev/null 2>&1; then cc_bin=$c; break; fi
done

use_prebuilt=""
prebuilt=$(prebuilt_for_arch)

# an explicit --prebuilt wins, but only where it can actually execute
if [ "$want_prebuilt" = yes ]; then
    if [ "$termux" != yes ]; then
        warn "the prebuilt binaries are Android/Termux only - build from source here:"
        warn "    bash install.sh --source"
        exit 1
    fi
    if [ -n "$prebuilt" ] && [ -x "$prebuilt" ]; then
        use_prebuilt=$prebuilt
    else
        mkdir -p "$here/prebuilt"
        if [ -z "$prebuilt" ]; then
            warn "no automated build for $(uname -m)"
            exit 1
        fi
        if ! github_prebuilt "$prebuilt"; then
            warn "could not download $prebuilt from GitHub, and there is no local copy"
            warn "build it here instead: bash install.sh --source"
            exit 1
        fi
        say "  got       $prebuilt (from the latest release)"
        use_prebuilt=$prebuilt
    fi
fi

if [ -z "$use_prebuilt" ] && [ -z "$cc_bin" ] && [ "$termux" = yes ] &&
   [ "$do_deps" != no ]; then
    say "  no compiler found - installing clang and make"
    termux_install clang make || diagnose_deps clang make
    for c in clang cc gcc; do
        if command -v "$c" >/dev/null 2>&1; then cc_bin=$c; break; fi
    done
fi

if [ -z "$use_prebuilt" ] && [ -z "$cc_bin" ]; then
    if [ -n "$prebuilt" ] && [ "$termux" = yes ] &&
       { [ -x "$prebuilt" ] || { mkdir -p "$here/prebuilt" && github_prebuilt "$prebuilt"; }; }; then
        use_prebuilt=$prebuilt
        say "  no compiler here - using the released Android build"
        say "  $use_prebuilt ($(du -h "$use_prebuilt" | cut -f1), NDK r27c, Android API 24)"
    else
        warn "no C compiler found, and no prebuilt binary for $(uname -m)."
        warn "On Termux: apt update && apt install clang make"
        exit 1
    fi
fi

if [ -z "$use_prebuilt" ]; then
    say "  compiler  $cc_bin ($("$cc_bin" --version 2>/dev/null | head -1 | cut -c1-60))"
    if ! command -v make >/dev/null 2>&1; then
        if [ "$termux" = yes ] && [ "$do_deps" != no ]; then
            say "  installing make"
            termux_install make || diagnose_deps make
        fi
        command -v make >/dev/null 2>&1 || { warn "make is missing."; exit 1; }
    fi
fi

# ------------------------------------------------------------------- build
bin=$here/native/prism
bin_path_short=${bin#"$here"/}
if [ -z "$use_prebuilt" ] && [ "$do_build" != no ]; then
    step "2. build"
    if ! make -C "$here/native" CC="${cc_bin:-cc}" >/tmp/prism-install-build.log 2>&1; then
        warn "build failed - last 20 lines:"
        tail -20 /tmp/prism-install-build.log >&2
        warn "full log: /tmp/prism-install-build.log"
        exit 1
    fi
    nwarn=$(grep -c 'warning:' /tmp/prism-install-build.log || true)
    if [ "${nwarn:-0}" = 0 ]; then
        say "  built     $bin_path_short, no compiler warnings"
    else
        say "  built     $bin_path_short ($nwarn compiler warnings - see the log)"
    fi
elif [ -n "$use_prebuilt" ]; then
    step "2. build"
    say "  skipped   running the prebuilt instead"
    bin=$use_prebuilt
    bin_path_short=${bin#"$here"/}
else
    step "2. build"
    say "  skipped   --no-build"
fi
[ -x "$bin" ] || { warn "no binary at $bin"; exit 1; }

# --------------------------------------------------------------- smoke test
step "3. check it runs"
if ( cd "$here" && "$bin" check examples/01_sphere.prism >/tmp/prism-install-check.log 2>&1 ); then
    say "  parse+lex     ok"
else
    warn "the binary could not parse examples/01_sphere.prism:"
    tail -5 /tmp/prism-install-check.log >&2
    exit 1
fi
size=""
[ -t 0 ] && size=$(stty size 2>/dev/null | awk '{print $2"x"$1}')
size=${size:-46x22}
if "$bin" ui --dump /tmp/prism-install-frame.txt --size "$size" \
        --file "$here/examples/01_sphere.prism" >/dev/null 2>&1 &&
   head -1 /tmp/prism-install-frame.txt | grep -q '^PRISMFRAME 1'; then
    say "  ui frame      ok at $size"
else
    warn "the UI could not draw a frame at $size"
    exit 1
fi

# ---------------------------------------------------------------- launcher
step "4. install the launcher"
mkdir -p "$bindir"
if [ -f "$launcher" ] && ! grep -qF "$marker" "$launcher"; then
    cp "$launcher" "$launcher.bak"
    say "  existing $launcher not ours - kept as $launcher.bak"
fi
tmp=$(mktemp "${TMPDIR:-/tmp}/prism-launcher.XXXXXX")
{
    printf '#!%s\n' "$(command -v bash || command -v sh)"
    printf '%s\n' "$marker"
    printf '# points at this checkout; re-run install.sh if the repo moves\n'
    printf 'exec "%s" "$@"\n' "$bin"
} >"$tmp"
chmod 755 "$tmp"
mv "$tmp" "$launcher"
say "  wrote     $launcher -> $bin"

case ":$PATH:" in
*":$bindir:"*) ;;
*) say "  note      $bindir is not on PATH; add it or call $launcher directly" ;;
esac

# ------------------------------------------------------------- extra keys
if [ "$do_keys" = yes ]; then
    step "5. Termux extra keys"
    props=${HOME}/.termux/termux.properties
    mkdir -p "$(dirname "$props")"
    touch "$props"
    if grep -qF "$marker extra-keys" "$props" 2>/dev/null; then
        say "  already there ($props)"
    else
        {
            printf '\n%s extra-keys\n' "$marker"
            printf "extra-keys = [['ESC','/','-','HOME','UP','END','PGUP'],"
            printf "['TAB','CTRL','ALT','LEFT','DOWN','RIGHT','PGDN']]\n"
        } >>"$props"
        say "  added to $props"
    fi
    command -v termux-reload-settings >/dev/null 2>&1 && termux-reload-settings >/dev/null 2>&1 || true
fi

# ------------------------------------------------------------------ next
step "done"
cat <<EOF
  $name run $here/examples/01_sphere.prism
  $name ui  $here/examples/03_stilllife.prism

  keys: 1-6 views, space play, e edit the caret line (enter re-runs),
        x panes (auto / code only / code + render), ? help, q quit
  on a phone the editor keeps code on the left and the render on the right.
EOF
