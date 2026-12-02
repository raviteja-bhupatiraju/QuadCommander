# Quad Commander

A native quad-pane file manager in modern C++23 with wxWidgets. Up to four
independent browser panes, keyboard-first navigation, a small memory footprint,
one codebase for Windows, macOS and Linux (GTK3). MIT licensed.

![Quad Commander: four panes with folder tabs, workspaces in the title bar and an integrated terminal](docs/images/screenshot.png)

## Features

Layouts (single, two, three in four orientations, 2x2 grid) with draggable
splitters and a highlighted active pane; per-pane tabs, history, sort, filter
and view mode; details view (virtual, 100k rows), list, icon and thumbnail
views; breadcrumb address bar with autocomplete; lazy folder tree; quick filter
(text, wildcard, regex); colour rules; copy/move/delete with a queue, progress,
conflict dialog, trash, undo, pause/resume; clipboard interop with the OS file
manager; drag and drop; batch rename; search (name, size, date, content);
properties; CSV/TXT/HTML export and print; preview panel; on-demand folder sizes
in the size column; favorites and recent locations; settings dialog with
editable shortcuts; single instance; portable mode; saved layouts. See
`docs/STATUS.md` for the exact state of every feature.

## Build

Dependencies (assumed present): a C++23 compiler, CMake 3.24+, Ninja, wxWidgets
3.2+ (3.3 enables the dark-mode switch). doctest is fetched by CMake.

    cmake --preset release && cmake --build --preset release     # or: debug, asan-ubsan, tsan
    ctest --preset debug                                          # unit + integration tests
    sh scripts/run-self-test.sh build/debug/src/app/quadcommander # GUI smoke test on a private Xvfb (no window appears)
    scripts/gui-test-dn1.sh                                        # GUI smoke test of the Windows build under Wine on dn1
    build/release/tools/bench/qc_bench 100000                     # performance numbers

Cross-build a Windows exe from Linux/WSL: `scripts/cross-windows.sh` (MinGW-w64;
`WXVER=3.3.3` builds against the wxWidgets version the MSVC/vcpkg build uses;
builds static wxWidgets once into `~/.cache/quadcommander-cross`, then writes
`dist/windows-cross/quadcommander.exe`). This build is for testing (it is what
`scripts/gui-test-dn1.sh` runs under Wine); the installer and `run.ps1` use only
the native MSVC build. From WSL the exe can be run directly, e.g.
`dist/windows-cross/quadcommander.exe --self-test`. To start the native MSVC
build from WSL: `scripts/run-windows.sh [paths...]` builds `dist\win` first when
it is missing or older than the sources (`--build` forces it, `--dry-run` only
prints), turns WSL paths into Windows paths and starts the app detached.

Linux packages: `scripts/package-linux.sh [deb|rpm|appimage|all]` writes a
Debian `.deb`, a Fedora/RHEL `.rpm` and an AppImage to `dist/linux/` (needs
`fakeroot`/`rpmbuild`/`patchelf`; the AppImage tool is downloaded once).
Packages need a glibc, libstdc++ and wxWidgets at least as new as the build
machine's, so build on the oldest distribution you support (the CI job builds on
Ubuntu 24.04). The deb states the glibc/libstdc++ versions it needs; the rpm
derives its dependencies from the binary; the AppImage bundles wxWidgets and the
C++ runtime and uses the host's GTK.

Nix: `nix run github:raviteja-bhupatiraju/QuadCommander` runs it, `nix build` builds it, and
`overlays.default` adds `pkgs.quadcommander` (`flake.nix`, `nix/package.nix`; wxWidgets from nixpkgs).
Tests and tools are off in that build (the tests fetch doctest at configure time).

Windows installer (Inno Setup 6): `make-installer.cmd` (double-click) or
`.\scripts\make-installer.ps1` packages the statically linked exe
(`dist\win\quadcommander.exe`, built first if missing; only MSVC builds are
shipped) into `dist\installer\QuadCommander-<version>-setup.exe`. It offers
per-user or all-users install, a desktop icon, an "Open in Quad Commander"
folder context-menu entry and portable mode, and upgrades in place. Native MSVC
build (static runtime, fat LTO): `build.cmd` or `.\scripts\build-release.ps1`,
from any PowerShell. It finds Visual Studio, loads its environment, and on first
run sets up vcpkg + static wxWidgets under `%LOCALAPPDATA%\QuadCommander\vcpkg`
(about 15 minutes, needs git). Output: `dist\win\quadcommander.exe`. macOS:
`cmake --build <dir> --target dmg`. Linux: `cmake --install <dir>` installs the
binary, `.desktop` file and icon. `-DQC_STATIC_WX=ON` (or the
`release-static-wx` preset) links wxWidgets statically.

## Workspaces

A workspace is a whole setup: layout, panes, tabs, folders and view settings.
Open workspaces show as tabs (on Windows in the title bar, elsewhere in the
toolbar); each keeps its own panes, so switching is instant and keeps folders,
scroll positions and selections. Open a saved one with "+", the Workspaces menu
or Ctrl+Alt+1..9; Ctrl+Alt+PageDown/PageUp switches. An amber dot marks unsaved
changes; Ctrl+S saves (an unsaved workspace asks for a name). Right-click a tab
to rename it (renaming a saved workspace renames its file; naming an unsaved one
saves it), save as, revert or close. Open workspaces, unsaved changes included,
come back after a restart. Workspaces > Manage Saved Workspaces renames,
deletes, exports/imports and picks the one that opens at startup. Saved
workspaces live in `<config dir>/workspaces/*.qcl` (older versions used
`configs/`, which is moved on first start); `quadcommander --layout NAME` opens
one by name.

## Command line

`quadcommander [paths...] [--layout FILE] [--new-instance] [--portable] [--safe-mode] [--version] [--self-test]`
Paths open in panes in order. A `portable.flag` file next to the executable (or
`--portable`) keeps settings in `data/`.

## Keyboard shortcuts (Ctrl is Cmd on macOS; all are editable in Settings)

Tab / Shift+Tab switch panes, Ctrl+1..4 focus a pane; arrows, Enter open,
Backspace up, Alt+Left/Right history; Alt+Shift+Enter folder sizes, F2 rename,
F4 integrated terminal (inside the pane it was opened from; the arrow beside "+
New tab" opens PowerShell, Command Prompt, any WSL distribution or another
Windows Terminal profile, or another shell from /etc/shells), F5 copy to other
pane, F6 move, F7 new folder, Delete trash, Shift+Delete permanent, Ctrl+C/X/V
clipboard, Ctrl+Z undo, Ctrl+A select all, Ctrl+T/W/Shift+T tabs, Ctrl+L address
bar, Ctrl+F search, Ctrl+H hidden files, Ctrl+M maximize pane, F3 preview, F9
external terminal, Alt+Enter properties, F1 lists everything (grouped,
searchable). Drag a tab onto another pane's tab bar to move it there; closing a
pane's last tab closes the pane (the layout shrinks); double-click a tab (or the
empty tab bar) to duplicate it. Drop folders on a pane's tab bar to open them as
new tabs (between tabs or after the last one); dropping on the middle of a tab
copies into that tab's folder (Shift moves).

## Architecture

- `qc_core` (no wx): directory model, sorting, filters, `PaneModel`,
  file-operation planner/executor/queue/undo, settings, session, favorites,
  colour rules, search, batch rename, thread pool, logging interface.
- `qc_platform`: `IPlatform` per OS (volumes, trash, launching, attributes, fast
  copy, clipboard formats), plus a fake for tests.
- `qc_ui`: pane panel, views, address bar, tree, dialogs. `qc_app`: frame,
  command registry, settings, session, CLI, IPC.
- All menus, toolbar, context menus and shortcuts dispatch through one
  `CommandRegistry`.

### Threading

One bounded pool for listing/search/sizes/thumbnails and one for file
operations. Every async request carries a generation token; stale results are
dropped. Results reach the UI via `CallAfter`. No blocking filesystem call is
made on the UI thread except inside modal, user-initiated dialogs (properties
attributes) and the wx MIME icon lookup (see DECISIONS).

### Memory design

Entries are 40-byte structs with names in a per-listing arena and interned
extensions; display strings are formatted lazily into a small bounded cache; the
details view is a virtual `wxListCtrl`; icons are cached by extension with a
cap; thumbnails use a byte-capped LRU. Selection is tracked by name, not row.
