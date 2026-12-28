#!/bin/sh
# Regenerates docs/screenshots of the real TUI by dumping frames headlessly and
# rasterising them with PIL.  Development aid only.
set -e
cd "$(dirname "$0")/.."
P=./native/prism
S=tools/tui_shot.py
F=${TMPDIR:-/tmp}/prism_frames
mkdir -p "$F"

shot() {  # shot <name> <size> <tab> <file> [extra args...]
    name=$1; size=$2; tab=$3; file=$4; shift 4
    $P ui --dump "$F/$name.txt" --size "$size" --tab "$tab" --file "$file" "$@"
    python3 $S "$F/$name.txt" shots/$name.png --font-size 15 >/dev/null
    echo "shots/$name.png"
}

shot 01_editor   132x38 0 examples/04_cleanup.prism
shot 02_render   132x38 1 examples/03_stilllife.prism
shot 03_passes   132x38 3 examples/01_sphere.prism  --step 3
shot 04_diff     132x38 3 examples/02_lods.prism    --keys "gjjjjjjjjjd"
shot 05_mesh     132x38 2 examples/03_stilllife.prism --keys "jj"
shot 06_stats    132x38 4 examples/05_tour.prism
shot 07_help     132x38 5 examples/01_sphere.prism
shot 08_ascii    100x30 0 examples/04_cleanup.prism --ascii
shot 09_small    80x24  1 examples/05_tour.prism
shot 10_edit     132x38 0 examples/01_sphere.prism --keys "kkkkkke"
# a phone-sized pane (Termux): the chrome goes compact under 72 columns
shot 11_phone    46x22  0 examples/03_stilllife.prism
