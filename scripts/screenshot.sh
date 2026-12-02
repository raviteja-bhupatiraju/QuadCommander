#!/bin/sh
# Dev aid: launches the app on a private Xvfb display with four sample folders and saves a PNG.
# Usage: scripts/screenshot.sh out.png [path/to/quadcommander]
OUT="${1:-/tmp/qc-shot.png}"; APP="${2:-build/debug/src/app/quadcommander}"
N=200
while [ -e "/tmp/.X11-unix/X$N" ] || [ -e "/tmp/.X$N-lock" ]; do N=$((N + 1)); done
D=$(mktemp -d)
for d in a b c d; do mkdir -p "$D/$d/sub" "$D/$d/Documents"; for i in 1 2 3 4 5 6; do echo hi > "$D/$d/report$i.txt"; done; echo x > "$D/$d/photo.png"; echo x > "$D/$d/archive.zip"; echo x > "$D/$d/main.cpp"; done
Xvfb ":$N" -screen 0 1400x850x24 -nolisten tcp -extension GLX >/dev/null 2>&1 &
XP=$!; sleep 2
env -u WAYLAND_DISPLAY GDK_BACKEND=x11 DISPLAY=":$N" "$APP" --safe-mode --new-instance "$D/a" "$D/b" "$D/c" "$D/d" >/dev/null 2>&1 &
AP=$!; sleep 8
DISPLAY=":$N" timeout 20 import -window root "$OUT"
kill $AP 2>/dev/null; sleep 1; kill $XP 2>/dev/null; rm -rf "$D"
