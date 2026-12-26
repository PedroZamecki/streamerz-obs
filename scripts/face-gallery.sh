#!/bin/bash
# Save the synthetic libobs gallery. Run on a private display.
set -euo pipefail
out=$(realpath -m "${1:?output directory}")
mkdir -p "$out"
temp=$(mktemp -d)
trap 'rm -rf "$temp"' EXIT
mkfifo "$temp/movie"
ffmpeg -loglevel error -y -f rawvideo -pixel_format rgba -video_size 1280x720 -framerate 30 -i "$temp/movie" \
    -an -pix_fmt yuv420p -threads 2 -c:v libx264 -preset veryfast -crf 18 "$out/gallery.mp4" &
encoder=$!
if ! FACE_PICTURES="$temp" FACE_VIDEO="$temp/movie" "${2:-build/face-test}"; then
    kill "$encoder" 2>/dev/null || true
    exit 1
fi
wait "$encoder"
for image in "$temp"/*.rgba; do
    name=$(basename "$image" .rgba)
    ffmpeg -loglevel error -y -f rawvideo -pixel_format rgba -video_size 1280x720 -i "$image" \
        -threads 1 -frames:v 1 "$out/$name.png"
done
