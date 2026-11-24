#!/bin/bash
# Collect what MPC Remote Screen Viewer saved on the Desktop into OUT_DIR.
#   bash collect.sh OUT_DIR
# PNG: moved, plus <name>_tab.png = the plugin tab area (1280 x 628 at y = 110).
# MOV: moved, plus frame count, duration and the gaps between stored frames
#      (the viewer stores only changed frames, so the gaps show how often the screen redraws).
set -euo pipefail
out="${1:?usage: collect.sh OUT_DIR}"
mkdir -p "$out"
shopt -s nullglob
found=0
for f in "$HOME/Desktop/Remote Screen "*.png "$HOME/Desktop/Remote Screen "*.mov; do
    found=1
    name="$(basename "$f" | tr ' ' '_')"
    mv "$f" "$out/$name"
    case "$name" in
    *.png)
        tab="$out/${name%.png}_tab.png"
        sips -c 628 1280 --cropOffset 110 0 "$out/$name" --out "$tab" >/dev/null
        echo "screenshot: $out/$name"
        echo "tab area:   $tab"
        ;;
    *.mov)
        echo "recording:  $out/$name"
        ffprobe -v error -select_streams v:0 -show_entries frame=pts_time -of csv=p=0 "$out/$name" |
            awk 'NR > 1 { d = $1 - p; s += d; if (d > m) m = d; n++ } { p = $1 }
                 END { if (n) printf "frames: %d  seconds: %.2f  redraws/s: %.1f  longest gap: %.0f ms\n", n + 1, p, n / s, m * 1000 }'
        echo "frames as PNG: ffmpeg -i \"$out/$name\" -vsync 0 \"$out/frame_%03d.png\""
        ;;
    esac
done
[ "$found" = 1 ] || { echo "nothing to collect: no 'Remote Screen *' files on the Desktop" >&2; exit 1; }
