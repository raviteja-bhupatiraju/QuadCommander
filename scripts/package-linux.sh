#!/bin/bash
# Builds Linux packages from the release build: Debian (.deb), Fedora/RHEL (.rpm) and AppImage.
#   scripts/package-linux.sh [deb|rpm|appimage|appdir|all]      (default: all; appdir = just the bundle tree)
# Output: dist/linux/. Needs: cmake, ninja, strip; deb: dpkg-deb + fakeroot; rpm: rpmbuild;
# appimage: patchelf, and curl for the one-time download of appimagetool (cached in ~/.cache).
#
# COMPATIBILITY: a package runs on distributions with a glibc/libstdc++/wxWidgets at least as new as the
# machine that built it. For the widest reach build on the OLDEST distribution you target (the GitHub
# workflow builds on Ubuntu 24.04). The deb declares the glibc/libstdc++ versions it needs; the rpm
# derives its dependencies from the binary's sonames automatically.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"
WHAT=${1:-all}
OUT=$ROOT/dist/linux
WORK=$ROOT/build/package-linux
CACHE=${QC_CACHE_DIR:-$HOME/.cache/quadcommander-pkg}
VERSION=$(sed -n 's/^project(QuadCommander VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
[ -n "$VERSION" ] || { echo "cannot read the version from CMakeLists.txt" >&2; exit 1; }
MACHINE=$(uname -m)
MAINTAINER=${QC_MAINTAINER:-Ravi Teja Bhupatiraju <noreply@quadcommander.invalid>}
DESCRIPTION="Quad-pane file manager with tabs, workspaces and an integrated terminal."

log() { printf '\n== %s\n' "$*"; }

build_release() {
  log "Release build"
  cmake --preset release >/dev/null
  cmake --build --preset release
}

# Installs into a clean staging tree (/usr layout) with a stripped binary and PNG icons.
stage() {
  rm -rf "$WORK/stage"
  cmake --install build/release --prefix "$WORK/stage/usr" >/dev/null
  strip --strip-unneeded "$WORK/stage/usr/bin/quadcommander"
  if command -v rsvg-convert >/dev/null; then
    for size in 48 128 256; do
      mkdir -p "$WORK/stage/usr/share/icons/hicolor/${size}x${size}/apps"
      rsvg-convert -w $size -h $size assets/quadcommander.svg -o "$WORK/stage/usr/share/icons/hicolor/${size}x${size}/apps/quadcommander.png"
    done
  fi
  command -v desktop-file-validate >/dev/null && desktop-file-validate "$WORK/stage/usr/share/applications/quadcommander.desktop" || true
}

# Highest GLIBC_x.y symbol version the binary needs (for the deb's libc6 dependency).
max_symver() { # $1 = GLIBC | GLIBCXX
  objdump -T "$WORK/stage/usr/bin/quadcommander" | grep -o "$1_[0-9.]*" | sed "s/$1_//" | sort -V | tail -1
}

# libstdc++ symbol version -> the GCC release that introduced it (for the deb's libstdc++6 dependency).
gcc_for_glibcxx() {
  case "$1" in
    3.4.2[0-8]) echo 10 ;; 3.4.29) echo 11 ;; 3.4.30) echo 12 ;; 3.4.31|3.4.32) echo 13 ;;
    3.4.33) echo 14 ;; 3.4.34) echo 15 ;; 3.4.3[5-9]) echo 16 ;; *) echo 4.8 ;;
  esac
}

package_deb() {
  command -v dpkg-deb >/dev/null && command -v fakeroot >/dev/null || { echo "deb needs dpkg-deb and fakeroot" >&2; return 1; }
  log "Debian package"
  local arch; case "$MACHINE" in x86_64) arch=amd64 ;; aarch64) arch=arm64 ;; *) arch=$MACHINE ;; esac
  local libc cxx gcc root="$WORK/deb"
  libc=$(max_symver GLIBC); cxx=$(max_symver GLIBCXX); gcc=$(gcc_for_glibcxx "$cxx")
  rm -rf "$root"; mkdir -p "$root/DEBIAN"
  cp -a "$WORK/stage/usr" "$root/usr"
  # Debian policy: documentation lives in /usr/share/doc/<package>; a copyright file is required.
  mkdir -p "$root/usr/share/doc/quadcommander"
  cp LICENSE "$root/usr/share/doc/quadcommander/copyright"
  local size; size=$(du -sk "$root/usr" | cut -f1)
  cat > "$root/DEBIAN/control" <<CTL
Package: quadcommander
Version: $VERSION
Section: utils
Priority: optional
Architecture: $arch
Maintainer: $MAINTAINER
Installed-Size: $size
Depends: libwxgtk3.2-1t64 | libwxgtk3.2-1, libgtk-3-0t64 | libgtk-3-0, libc6 (>= ${libc:-2.31}), libstdc++6 (>= $gcc)
Description: $DESCRIPTION
 Quad Commander shows up to four folders at once, with tabs, per-pane filters,
 colour rules, a copy/move queue with undo, batch rename, search and named
 configurations you can switch between for different tasks.
CTL
  mkdir -p "$OUT"
  fakeroot dpkg-deb --build --root-owner-group "$root" "$OUT/quadcommander_${VERSION}_${arch}.deb" >/dev/null
  dpkg-deb -I "$OUT/quadcommander_${VERSION}_${arch}.deb" | sed -n '1,14p'
  echo "Depends were derived from: glibc >= $libc, libstdc++ (GLIBCXX_$cxx = GCC $gcc)"
}

package_rpm() {
  command -v rpmbuild >/dev/null || { echo "rpm needs rpmbuild" >&2; return 1; }
  log "RPM package"
  local top="$WORK/rpm"
  rm -rf "$top"; mkdir -p "$top"/{BUILD,RPMS,SOURCES,SPECS,SRPMS,BUILDROOT}
  cat > "$top/SPECS/quadcommander.spec" <<SPEC
Name:           quadcommander
Version:        $VERSION
Release:        1
Summary:        Quad-pane file manager
License:        MIT
BuildArch:      $MACHINE
# Dependencies (wxWidgets, GTK3, libstdc++ ...) are found automatically from the binary's sonames.
%description
$DESCRIPTION

%global debug_package %{nil}
%global __os_install_post %{nil}

%install
mkdir -p %{buildroot}
cp -a $WORK/stage/usr %{buildroot}/usr

%files
%{_bindir}/quadcommander
%{_datadir}/applications/quadcommander.desktop
%{_datadir}/icons/hicolor/*/apps/quadcommander.*
%license %{_docdir}/quadcommander/LICENSE
%doc %{_docdir}/quadcommander/README.md
SPEC
  rpmbuild -bb --define "_topdir $top" --define "_build_id_links none" \
    --define "_prefix /usr" --define "_exec_prefix /usr" --define "_bindir /usr/bin" --define "_datadir /usr/share" --define "_docdir /usr/share/doc" "$top/SPECS/quadcommander.spec" >"$top/rpmbuild.log" 2>&1 || { tail -20 "$top/rpmbuild.log"; return 1; }
  mkdir -p "$OUT"
  cp "$top"/RPMS/*/*.rpm "$OUT/"
  local rpm; rpm=$(ls "$OUT"/quadcommander-*.rpm | tail -1)
  rpm -qp --info "$rpm" | sed -n '1,8p'
  echo "Requires:"; rpm -qp --requires "$rpm" | sed 's/^/  /' | head -20
}

# What goes into the AppImage: wxWidgets and its private helpers, plus the C++ runtime. Everything else
# (glibc, GTK, X11/Wayland, GPU drivers, curl/ssl ...) comes from the host: bundling those breaks themes,
# input methods and graphics drivers. Add a name here if the target distribution lacks a library.
BUNDLE='^(libwx_|libstdc\+\+|libgcc_s|libpcre2-32|libmspack|libSDL2|libtiff|libjpeg|libwebp|libsharpyuv|libjbig|libdeflate|libLerc)'

# Builds $WORK/AppDir (the application plus its private libraries). Also used to run the GUI tests on
# another machine without installing wxWidgets there (scripts/gui-test-dn1.sh).
build_appdir() {
  command -v patchelf >/dev/null || { echo "appimage needs patchelf" >&2; return 1; }
  local app="$WORK/AppDir"
  rm -rf "$app"; mkdir -p "$app/usr/lib"
  cp -a "$WORK/stage/usr/bin" "$WORK/stage/usr/share" "$app/usr/"
  local bundled=0
  while read -r name _ path _; do
    [ -n "$path" ] && [ -f "$path" ] || continue
    local base; base=$(basename "$path")
    [[ "$base" =~ $BUNDLE ]] || continue
    cp -L "$path" "$app/usr/lib/$base"; bundled=$((bundled + 1))
    patchelf --set-rpath '$ORIGIN' "$app/usr/lib/$base" 2>/dev/null || true
  done < <(ldd "$app/usr/bin/quadcommander" | grep '=>')
  patchelf --set-rpath '$ORIGIN/../lib' "$app/usr/bin/quadcommander"
  echo "bundled $bundled libraries: $(ls "$app/usr/lib" | tr '\n' ' ' | cut -c1-200)"
  cat > "$app/AppRun" <<'RUN'
#!/bin/sh
HERE=$(dirname "$(readlink -f "$0")")
export LD_LIBRARY_PATH="$HERE/usr/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec "$HERE/usr/bin/quadcommander" "$@"
RUN
  chmod +x "$app/AppRun"
  cp "$app/usr/share/applications/quadcommander.desktop" "$app/quadcommander.desktop"
  cp assets/quadcommander.svg "$app/quadcommander.svg"
  ln -sf quadcommander.svg "$app/.DirIcon"
}

package_appimage() {
  log "AppImage"
  build_appdir
  local app="$WORK/AppDir"
  mkdir -p "$CACHE" "$OUT"
  local tool="$CACHE/appimagetool-$MACHINE.AppImage"
  if [ ! -x "$tool" ]; then
    curl -fL -o "$tool" "https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-$MACHINE.AppImage"
    chmod +x "$tool"
  fi
  # APPIMAGE_EXTRACT_AND_RUN lets the tool run without FUSE (containers, CI).
  local file="$OUT/QuadCommander-$VERSION-$MACHINE.AppImage"
  ARCH=$MACHINE APPIMAGE_EXTRACT_AND_RUN=1 "$tool" --no-appstream "$app" "$file" >"$WORK/appimagetool.log" 2>&1 || { tail -15 "$WORK/appimagetool.log"; return 1; }
  ls -la "$file" | awk '{printf "%s  %.1f MB\n", $9, $5/1048576}'
}

mkdir -p "$WORK" "$OUT"
build_release
stage
case "$WHAT" in
  deb) package_deb ;;
  rpm) package_rpm ;;
  appimage) package_appimage ;;
  appdir) log "AppDir"; build_appdir; echo "$WORK/AppDir" ;;
  all) package_deb; package_rpm; package_appimage ;;
  *) echo "usage: $0 [deb|rpm|appimage|all]" >&2; exit 2 ;;
esac
echo; echo "Packages in $OUT:"; ls -la "$OUT" | tail -n +2 | awk '{printf "  %s  %.1f MB\n", $9, $5/1048576}'
