#!/bin/bash
# face-gallery.sh OUT [face-test]: pictures and a film of every look on the drawn head. Run under a hidden display or
# scripts/on-card.sh. After a change to the art that is meant, copy OUT/looks.png to tests/looks.png.
set -euo pipefail
out=$(realpath -m "${1:?output folder}")
test=$(realpath "${2:-build/face-test}")
mkdir -p "$out"
temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT
"$test" looks "$temp" > /dev/null
for image in "$temp"/*.ppm; do
    ffmpeg -loglevel error -y -i "$image" -threads 1 -frames:v 1 "$out/$(basename "$image" .ppm).png"
done
mkfifo "$temp/film"
ffmpeg -loglevel error -y -f rawvideo -pixel_format rgba -video_size 1280x720 -framerate 30 -i "$temp/film" \
    -an -pix_fmt yuv420p -threads 2 -c:v libx264 -preset veryfast -crf 20 "$out/looks.mp4" &
encoder=$!
"$test" film "$temp/film" > /dev/null || { kill "$encoder" 2>/dev/null || true; exit 1; }
wait "$encoder"
