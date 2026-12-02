#!/bin/sh
# Cross-builds quadcommander.exe for Windows (x64) from Linux/WSL with MinGW-w64.
#   scripts/cross-windows.sh          build everything (wxWidgets first time only, ~15 min)
#   scripts/cross-windows.sh deps     only build/install the static wxWidgets for MinGW
#   scripts/cross-windows.sh clean    remove the cross build directory (keeps the wx cache)
# Needs: x86_64-w64-mingw32-g++ + windres, cmake, ninja, make, curl, tar. Output: dist/windows-cross/
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
WXVER=${WXVER:-3.2.12}
# wxWidgets is built once into a cache outside the repo (ext4 is much faster than /mnt/c).
CACHE=${QC_CROSS_DIR:-$HOME/.cache/quadcommander-cross}
PREFIX=$CACHE/wx-$WXVER-mingw64
BUILD=$ROOT/build/windows-cross
JOBS=${JOBS:-$(nproc)}
HOST=x86_64-w64-mingw32

for tool in $HOST-g++ $HOST-windres cmake ninja make curl tar; do
  command -v "$tool" >/dev/null || { echo "missing tool: $tool" >&2; exit 1; }
done

build_wx() {
  [ -x "$PREFIX/bin/wx-config" ] && return 0
  mkdir -p "$CACHE/src"
  cd "$CACHE/src"
  TARBALL=wxWidgets-$WXVER.tar.bz2
  [ -f "$TARBALL" ] || curl -fL -o "$TARBALL" "https://github.com/wxWidgets/wxWidgets/releases/download/v$WXVER/$TARBALL"
  rm -rf "wxWidgets-$WXVER" "$CACHE/build-wx"
  tar xf "$TARBALL"
  mkdir -p "$CACHE/build-wx" && cd "$CACHE/build-wx"
  # Static, unicode, release; bundled image/zlib/regex/expat libraries so nothing else is needed.
  # 3.3 is always Unicode and has no 3.0 compatibility layer: its configure rejects those options.
  case "$WXVER" in
    3.2.*) OLDOPTS="--enable-unicode --disable-compat30" ;;
    *) OLDOPTS="" ;;
  esac
  "$CACHE/src/wxWidgets-$WXVER/configure" --host=$HOST --build="$("$CACHE/src/wxWidgets-$WXVER/config.guess")" \
    --prefix="$PREFIX" --with-msw --disable-shared --disable-debug $OLDOPTS \
    --disable-webview --disable-mediactrl --without-opengl \
    --with-libpng=builtin --with-libjpeg=builtin --with-libtiff=builtin --with-zlib=builtin \
    --with-regex=builtin --with-expat=builtin CXXFLAGS="-O2" CFLAGS="-O2"
  make -j"$JOBS"
  make install
}

case "${1:-all}" in
  clean) rm -rf "$BUILD"; exit 0 ;;
  deps) build_wx; echo "wxWidgets $WXVER (MinGW) installed in $PREFIX"; exit 0 ;;
esac

build_wx
cd "$ROOT"
cmake -S . -B "$BUILD" -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mingw64.cmake \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INTERPROCEDURAL_OPTIMIZATION=OFF \
  -DQC_BUILD_TESTS=OFF -DQC_BUILD_TOOLS=ON -DQC_STATIC_WX=ON \
  -DwxWidgets_CONFIG_EXECUTABLE="$PREFIX/bin/wx-config" -DwxWidgets_ROOT_DIR="$PREFIX" \
  -DQC_WX_PREFIX="$PREFIX"
cmake --build "$BUILD"
mkdir -p "$ROOT/dist/windows-cross"
cp "$BUILD/src/app/quadcommander.exe" "$ROOT/dist/windows-cross/"
cp "$BUILD/tools/bench/qc_bench.exe" "$ROOT/dist/windows-cross/" 2>/dev/null || true
$HOST-strip "$ROOT/dist/windows-cross/"*.exe
ls -la "$ROOT/dist/windows-cross/"
echo "Done: dist/windows-cross/quadcommander.exe (copy it to Windows; a portable.flag next to it makes it portable)"
