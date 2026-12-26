#!/bin/bash
# on-card.sh CMD...  runs CMD on the real graphics card without a window on the screen in use: a headless
# compositor of its own, which ends with it.
set -euo pipefail
dir=$(mktemp -d)
chmod 700 "$dir"
echo "output HEADLESS-1 resolution 1920x1080" > "$dir/config"
env -u WAYLAND_DISPLAY -u DISPLAY -u SWAYSOCK XDG_RUNTIME_DIR="$dir" WLR_BACKENDS=headless WLR_LIBINPUT_NO_DEVICES=1 \
    sway -c "$dir/config" > "$dir/log" 2>&1 &
sway=$!
trap 'kill $sway 2>/dev/null; wait $sway 2>/dev/null; rm -rf "$dir"' EXIT
socket=
for _ in $(seq 100); do
    socket=$(find "$dir" -maxdepth 1 -name 'wayland-*' ! -name '*.lock' -printf '%f\n' | head -1)
    [ -n "$socket" ] && break
    kill -0 $sway 2>/dev/null || { cat "$dir/log" >&2; exit 1; }
    sleep 0.05
done
[ -n "$socket" ] || { echo "no compositor" >&2; exit 1; }
env -u DISPLAY XDG_RUNTIME_DIR="$dir" WAYLAND_DISPLAY="$socket" "$@"
