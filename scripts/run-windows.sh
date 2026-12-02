#!/bin/sh
# Runs the native Windows build (dist\win\quadcommander.exe) from WSL, building it first when it is
# missing or older than the sources (scripts/build-release.ps1: MSVC, static wxWidgets via vcpkg).
#   scripts/run-windows.sh [--build] [--dry-run] [paths or app options...]
#     --build     rebuild even if the exe looks current
#     --dry-run   only print what would be built and started
# Paths that exist in WSL are passed as Windows paths (/mnt/c/x -> C:\x, ~/x -> \\wsl.localhost\...).
# The app starts detached: closing this terminal leaves it running.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
EXE="$ROOT/dist/win/quadcommander.exe"
force=0 dry=0
while [ $# -gt 0 ]; do
  case "$1" in
    --build) force=1; shift ;;
    --dry-run) dry=1; shift ;;
    *) break ;;
  esac
done
command -v powershell.exe >/dev/null || { echo "powershell.exe not found: this needs WSL with Windows interop" >&2; exit 1; }

# Stale when any source, build file or resource changed after the exe was built.
stale() {
  [ ! -f "$EXE" ] && return 0
  [ -n "$(find "$ROOT/src" "$ROOT/cmake" "$ROOT/assets" "$ROOT/CMakeLists.txt" -type f -newer "$EXE" -print -quit 2>/dev/null)" ]
}

if [ "$force" = 1 ] || stale; then
  echo "Building the Windows release (scripts/build-release.ps1)..."
  if [ "$dry" = 1 ]; then
    echo "  [dry run] powershell.exe -File $(wslpath -w "$ROOT/scripts/build-release.ps1") -NoPause"
  else
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$(wslpath -w "$ROOT/scripts/build-release.ps1")" -NoPause
  fi
fi

# Arguments: existing WSL paths become Windows paths; everything else is passed unchanged.
winargs=""
for a in "$@"; do
  case "$a" in
    -*) w="$a" ;;
    *) if [ -e "$a" ]; then w=$(wslpath -w "$(realpath "$a")"); else w="$a"; fi ;;
  esac
  # Start-Process joins arguments with spaces and quotes none of them: wrap each in "..." (a
  # trailing backslash is doubled so it does not escape that quote), then into a PowerShell
  # single-quoted string (a ' inside is written '').
  case "$w" in *\\) w="$w\\" ;; esac
  winargs="$winargs,'\"$(printf %s "$w" | sed "s/'/''/g")\"'"
done
winargs=${winargs#,}

exe=$(wslpath -w "$EXE")
if [ -n "$winargs" ]; then
  cmd="Start-Process -FilePath '$exe' -ArgumentList $winargs"
else
  cmd="Start-Process -FilePath '$exe'"
fi
if [ "$dry" = 1 ]; then
  echo "  [dry run] powershell.exe -Command \"$cmd\""
  exit 0
fi
[ -f "$EXE" ] || { echo "The build did not produce $EXE" >&2; exit 1; }
# Start from a Windows folder: a WSL current directory makes Windows programs complain about UNC paths.
cd "$ROOT"
powershell.exe -NoProfile -Command "$cmd"
