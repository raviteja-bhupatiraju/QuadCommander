#!/bin/bash
# Pushes main and publishes (or replaces) the GitHub release for the version in CMakeLists.txt.
#   scripts/release.sh               # build Linux packages + Windows installer, push, move the tag, replace the assets
#   scripts/release.sh --no-build    # reuse what is in dist/ (e.g. after a build you ran yourself)
#   scripts/release.sh --dry-run     # print what would happen, change nothing
# Needs: git, gh (logged in). Builds: scripts/package-linux.sh (rpm and AppImage also need rpmbuild and patchelf: run the
# script as `nix shell nixpkgs#rpm nixpkgs#patchelf --command scripts/release.sh` where they are not installed) and scripts/make-installer.ps1 (powershell.exe, WSL).
# The tag v<version> is moved to HEAD and force-pushed; existing release assets with the same names are overwritten
# and the release text is kept. Refuses to run with uncommitted changes.
set -euo pipefail
cd "$(dirname "$0")/.."

BUILD=1 DRY=0
for a in "$@"; do
  case $a in
    --no-build) BUILD=0 ;;
    --dry-run) DRY=1 ;;
    *) echo "unknown option: $a" >&2; exit 2 ;;
  esac
done
run() { if [ "$DRY" = 1 ]; then echo "[dry-run] $*"; else "$@"; fi; }

VERSION=$(sed -n 's/^project(QuadCommander VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
[ -n "$VERSION" ] || { echo "cannot read the version from CMakeLists.txt" >&2; exit 1; }
TAG=v$VERSION
[ -z "$(git status --porcelain)" ] || { echo "uncommitted changes: commit them first" >&2; exit 1; }
[ "$(git branch --show-current)" = main ] || { echo "release from main only" >&2; exit 1; }

ASSETS=(
  "dist/installer/QuadCommander-$VERSION-setup.exe"
  "dist/linux/QuadCommander-$VERSION-x86_64.AppImage"
  "dist/linux/quadcommander_${VERSION}_amd64.deb"
  "dist/linux/quadcommander-$VERSION-1.x86_64.rpm"
  "dist/linux/quadcommander-$VERSION-nix.tar.gz"
)

if [ "$BUILD" = 1 ]; then
  echo "== building packages (Linux and Windows in parallel)"
  mkdir -p build
  if [ "$DRY" = 1 ]; then
    echo "[dry-run] scripts/package-linux.sh all; make-installer.ps1 -Rebuild -NoPause"
  else
    scripts/package-linux.sh all >build/release-linux.log 2>&1 & lin=$!
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$(wslpath -w scripts/make-installer.ps1)" -Rebuild -NoPause >build/release-win.log 2>&1 & win=$!
    rc=0
    wait "$lin" || { echo "Linux packaging failed: build/release-linux.log" >&2; rc=1; }
    wait "$win" || { echo "Windows installer failed: build/release-win.log" >&2; rc=1; }
    [ "$rc" = 0 ] || exit 1
  fi
fi

echo "== source archive for the Nix flake"
[ "$DRY" = 1 ] || git archive --prefix="quadcommander-$VERSION-nix/" HEAD | gzip -9 >"dist/linux/quadcommander-$VERSION-nix.tar.gz"

for f in "${ASSETS[@]}"; do
  [ "$DRY" = 1 ] || [ -f "$f" ] || { echo "missing: $f" >&2; exit 1; }
  [ "$DRY" = 1 ] || [ "$f" -nt CMakeLists.txt ] || echo "warning: $f is older than CMakeLists.txt" >&2
done

echo "== push main"
run git push origin main
echo "== move tag $TAG to $(git rev-parse --short HEAD)"
run git tag -f "$TAG" HEAD
run git push -f origin "refs/tags/$TAG"

echo "== release $TAG"
if gh release view "$TAG" >/dev/null 2>&1; then
  run gh release upload "$TAG" "${ASSETS[@]}" --clobber
else
  run gh release create "$TAG" "${ASSETS[@]}" --title "Quad Commander $VERSION" --generate-notes
fi
[ "$DRY" = 1 ] || gh release view "$TAG" --json url,assets --jq '.url, (.assets[] | "  \(.name)  \(.size) bytes")'
