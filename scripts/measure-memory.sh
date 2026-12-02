#!/bin/sh
# Idle resident memory with four panes open on a 1,000-entry folder.
# Method: private Xvfb display, app started with --safe-mode, RSS read from /proc/<pid>/status
# (VmRSS) after the listings settle. Usage: scripts/measure-memory.sh [path/to/quadcommander]
APP="${1:-build/release/src/app/quadcommander}"
N=100
while [ -e "/tmp/.X11-unix/X$N" ] || [ -e "/tmp/.X$N-lock" ]; do N=$((N + 1)); done
D=$(mktemp -d)
mkdir -p "$D/f"; i=0; while [ $i -lt 1000 ]; do : > "$D/f/file_$i.txt"; i=$((i + 1)); done
Xvfb ":$N" -screen 0 1600x1000x24 -nolisten tcp >/dev/null 2>&1 &
XP=$!; sleep 2
DISPLAY=":$N" "$APP" --safe-mode --new-instance "$D/f" "$D/f" "$D/f" "$D/f" >/dev/null 2>&1 &
AP=$!; sleep 10
grep -E "VmRSS|VmHWM|RssAnon|RssFile" /proc/$AP/status; grep -E "^Pss:" /proc/$AP/smaps_rollup
kill $AP 2>/dev/null; sleep 1; kill $XP 2>/dev/null; rm -rf "$D"
