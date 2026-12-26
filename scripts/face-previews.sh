#!/usr/bin/env bash
# face-previews.sh OUT [FACE-TEST]: the small pictures of each look that Streamerz shows in its gallery (its assets/faces).
# It needs ImageMagick, and a display for OBS: run it with xvfb-run, or with on-card.sh.
set -euo pipefail
out=$1 test=$(realpath "${2:-build/face-test}")
mkdir -p "$out"
raw=$(mktemp -d)
trap 'rm -rf "$raw"' EXIT
"$test" previews "$raw"
for file in "$raw"/*.rgb.b64; do
  base64 -d "$file" | magick -size 360x360 -depth 8 rgb:- -crop 284x284+38+36 +repage -resize 176x176 -quality 82 \
    "$out/$(basename "$file" .rgb.b64).webp"
done
