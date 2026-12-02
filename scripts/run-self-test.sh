#!/bin/sh
# Runs `quadcommander --self-test` on a private Xvfb display and returns the app's own exit code
# (some Xvfb builds abort at teardown, which would make plain `xvfb-run` report failure).
# Usage: scripts/run-self-test.sh [path/to/quadcommander]
APP="${1:-build/debug/src/app/quadcommander}"
N=100
while [ -e "/tmp/.X11-unix/X$N" ] || [ -e "/tmp/.X$N-lock" ]; do N=$((N + 1)); done  # the lock also exists where X11-unix is read-only (WSLg)
# No GLX: some GPU EGL stacks (e.g. WSL's) crash Xvfb while initialising it; the app needs none.
Xvfb ":$N" -screen 0 1600x1000x24 -nolisten tcp -extension GLX >/dev/null 2>&1 &
XPID=$!
sleep 1
# X11 only: under WSLg (or any Wayland session) GTK would otherwise open the window on the desktop.
env -u WAYLAND_DISPLAY GDK_BACKEND=x11 DISPLAY=":$N" "$APP" --self-test
RC=$?
kill "$XPID" 2>/dev/null
exit "$RC"
