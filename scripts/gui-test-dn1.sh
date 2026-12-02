#!/bin/bash
# Runs the GUI self-test of the WINDOWS build on the build server dn1 (Wine on a private Xvfb display),
# so no window ever appears on a desktop. The exe is cross-built here with MinGW (scripts/cross-windows.sh).
#   scripts/gui-test-dn1.sh              # cross-build, sync, run
#   scripts/gui-test-dn1.sh --no-build   # reuse dist/windows-cross/quadcommander.exe
# The Linux/GTK build's GUI test needs no desktop either: scripts/run-self-test.sh uses a private Xvfb locally.
# dn1 is shared: this uses its own Wine prefix (not the Inno Setup one), a free X display number, `nice`,
# and only stops the processes it started.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"
HOST=${QC_TEST_HOST:-dn1}
REMOTE=${QC_TEST_DIR:-code/quadcommander-guitest}

if [ "${1:-}" != "--no-build" ]; then
  scripts/cross-windows.sh >/tmp/cross-windows.log 2>&1 || { tail -20 /tmp/cross-windows.log; echo "cross build failed" >&2; exit 1; }
fi
EXE="$ROOT/dist/windows-cross/quadcommander.exe"
[ -f "$EXE" ] || { echo "no $EXE; run without --no-build" >&2; exit 1; }

echo "== sync to $HOST:$REMOTE"
ssh "$HOST" "mkdir -p \$HOME/$REMOTE"
rsync -a "$EXE" "$HOST:$REMOTE/"

echo "== GUI self-test on $HOST (Wine)"
set +e
ssh "$HOST" "REMOTE='$REMOTE' QC_OPS_TRACE='${QC_OPS_TRACE:-}' QC_TEST_DRAG='${QC_TEST_DRAG:-}' TAIL_LINES='${TAIL_LINES:-12}' TEST_TIMEOUT='${TEST_TIMEOUT:-150}' bash -s" <<'REMOTE_SCRIPT'
cd "$HOME/$REMOTE" || exit 3
export WINEPREFIX="$HOME/.cache/quadcommander-wine" WINEARCH=win64 WINEDEBUG=-all
# Optional dev switches are only passed on when set (an empty value would still count as "on").
for v in QC_OPS_TRACE QC_TEST_DRAG; do if [ -n "${!v}" ]; then export "$v"; else unset "$v"; fi; done
# A free display number well above the ones other lanes and users have (:0, :7, :100+...).
N=600
while [ -e "/tmp/.X11-unix/X$N" ] || [ -e "/tmp/.X$N-lock" ]; do N=$((N + 1)); done
Xvfb ":$N" -screen 0 1600x1000x24 -nolisten tcp >/dev/null 2>&1 &
XPID=$!
sleep 1
export DISPLAY=":$N"
[ -d "$WINEPREFIX" ] || { echo "(first run: creating the Wine prefix)"; nice -n 10 wineboot -u >/dev/null 2>&1; }
timeout ${TEST_TIMEOUT:-150} nice -n 10 wine ./quadcommander.exe --self-test 2>&1 | grep -v "^$" | tail -${TAIL_LINES:-12}
RC=${PIPESTATUS[0]}
WINEPREFIX="$WINEPREFIX" wineserver -k 2>/dev/null   # only this prefix's processes
kill "$XPID" 2>/dev/null                              # only the Xvfb started above
exit "$RC"
REMOTE_SCRIPT
RC=$?
echo "== result: exit code $RC"
exit "$RC"
