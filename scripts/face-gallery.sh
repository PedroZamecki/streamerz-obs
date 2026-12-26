#!/bin/bash
# face-gallery.sh OUT [face-test]: pictures and a film of every look on the drawn head. Run under a hidden display or
# scripts/on-card.sh. After a change to the art that is meant, copy OUT/looks.png to tests/looks.png.
set -euo pipefail
out=$(realpath -m "${1:?output folder}")
test=$(realpath "${2:-build/face-test}")
mkdir -p "$out"
temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT
"$test" looks "$temp" > /dev/null &
jobs=($!)
for part in 1 2 3; do
    mkfifo "$temp/$part"
    ffmpeg -loglevel error -y -f rawvideo -pixel_format rgba -video_size 1280x720 -framerate 30 -i "$temp/$part" \
        -an -pix_fmt yuv420p -threads 1 -c:v libx264 -preset veryfast -crf 20 "$temp/$part.mp4" &
    jobs+=($!)
    # A test that fails closes its end, and ffmpeg ends too.
    "$test" film "$temp/$part" "$part/3" > /dev/null &
    jobs+=($!)
done
for job in "${jobs[@]}"; do wait "$job"; done
printf "file '%s'\n" "$temp"/[123].mp4 > "$temp/list"
ffmpeg -loglevel error -y -f concat -safe 0 -i "$temp/list" -c copy "$out/looks.mp4"
for image in "$temp"/*.ppm; do
    ffmpeg -loglevel error -y -i "$image" -threads 1 -frames:v 1 "$out/$(basename "$image" .ppm).png"
done
