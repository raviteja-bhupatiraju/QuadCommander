# Quad Commander

A native quad-pane file manager in modern C++23 with wxWidgets. Up to four
independent browser panes, keyboard-first navigation, a small memory footprint,
one codebase for Windows, macOS and Linux (GTK3). MIT licensed.

![Quad Commander: four panes with folder tabs, workspaces in the title bar and an integrated terminal](docs/images/screenshot.png)

## Install

Download from the [latest release](../../releases/latest):

| Platform | File |
| --- | --- |
| Windows | `QuadCommander-<version>-setup.exe` |
| Linux (any distribution) | `QuadCommander-<version>-x86_64.AppImage` |
| Debian / Ubuntu | `quadcommander_<version>_amd64.deb` |
| Fedora / RHEL | `quadcommander-<version>-1.x86_64.rpm` |
| Nix | `nix run github:raviteja-bhupatiraju/QuadCommander` |

## Features

**Panes and views**

- Layouts: single, two, three (four orientations) and a 2x2 grid, with draggable splitters and a highlighted active pane
- Per pane: tabs, history, sort, filter and view mode
- Details view (virtual, 100k rows), list, icon and thumbnail views
- Breadcrumb address bar with autocomplete, lazy folder tree, preview panel
- Quick filter by text, wildcard or regex; colour rules

**Workspaces and terminal**

- Workspaces: whole setups (layout, panes, tabs, folders) open as tabs and are saved, restored and switched instantly
- Integrated terminal inside each pane, one set per folder tab, with Windows Terminal and WSL profiles on Windows

**File operations**

- Copy, move and delete with a queue, progress, conflict dialog, trash, undo, pause and resume
- Clipboard interop with the OS file manager, drag and drop
- Batch rename; search by name, size, date and content
- Properties; CSV, TXT and HTML export and print
- On-demand folder sizes in the size column

**Everything else**

- Favorites and recent locations
- Settings dialog with editable shortcuts (change, reset, export and import profiles)
- Single instance, portable mode

See `docs/STATUS.md` for the exact state of every feature.

## Build

Dependencies (assumed present): a C++23 compiler, CMake 3.24+, Ninja and wxWidgets 3.2+ (3.3 enables the dark-mode switch). doctest is fetched by CMake.

```sh
cmake --preset release && cmake --build --preset release     # or: debug, asan-ubsan, tsan
ctest --preset debug                                          # unit + integration tests
sh scripts/run-self-test.sh build/debug/src/app/quadcommander # GUI smoke test on a private Xvfb (no window appears)
scripts/gui-test-dn1.sh                                       # GUI smoke test of the Windows build under Wine on dn1
build/release/tools/bench/qc_bench 100000                     # performance numbers
```

### Windows

- **Native build** (MSVC, static runtime, fat LTO): `build.cmd` or `.\scripts\build-release.ps1`, from any PowerShell.
  - Finds Visual Studio and loads its environment.
  - On first run sets up vcpkg and static wxWidgets under `%LOCALAPPDATA%\QuadCommander\vcpkg` (about 15 minutes, needs git).
  - Output: `dist\win\quadcommander.exe`.
- **Installer** (Inno Setup 6): `make-installer.cmd` (double-click) or `.\scripts\make-installer.ps1`.
  - Packages the statically linked exe into `dist\installer\QuadCommander-<version>-setup.exe`; only MSVC builds are shipped.
  - Offers per-user or all-users install, a desktop icon, an "Open in Quad Commander" folder context-menu entry and portable mode; upgrades in place.
- **From WSL**: `scripts/run-windows.sh [paths...]` builds `dist\win` first when it is missing or older than the sources, turns WSL paths into Windows paths and starts the app detached. `--build` forces the build, `--dry-run` only prints.
- **Cross-build for testing**: `scripts/cross-windows.sh` (MinGW-w64) writes `dist/windows-cross/quadcommander.exe`.
  - `WXVER=3.3.3` builds against the wxWidgets version the MSVC/vcpkg build uses.
  - Static wxWidgets is built once into `~/.cache/quadcommander-cross`.
  - It is what `scripts/gui-test-dn1.sh` runs under Wine; the installer and `run.ps1` use only the native MSVC build.

### Linux

- **Packages**: `scripts/package-linux.sh [deb|rpm|appimage|all]` writes a `.deb`, an `.rpm` and an AppImage to `dist/linux/`.
  - Needs `fakeroot`, `rpmbuild` and `patchelf`; the AppImage tool is downloaded once.
  - Packages need a glibc, libstdc++ and wxWidgets at least as new as the build machine's, so build on the oldest distribution you support (the CI job builds on Ubuntu 24.04).
  - The deb states the glibc and libstdc++ versions it needs, the rpm derives its dependencies from the binary, and the AppImage bundles wxWidgets and the C++ runtime and uses the host's GTK.
- **Install from a build**: `cmake --install <dir>` installs the binary, `.desktop` file and icon.
- `-DQC_STATIC_WX=ON` (or the `release-static-wx` preset) links wxWidgets statically.

### Nix

- `nix run github:raviteja-bhupatiraju/QuadCommander` runs it and `nix build` builds it.
- `overlays.default` adds `pkgs.quadcommander` (`flake.nix`, `nix/package.nix`; wxWidgets from nixpkgs).
- Tests and tools are off in that build, because the tests fetch doctest at configure time.

### macOS

`cmake --build <dir> --target dmg`

## Workspaces

A workspace is a whole setup: layout, panes, tabs, folders and view settings.

- **Tabs.** Open workspaces show as tabs (on Windows in the title bar, elsewhere in the toolbar). Each keeps its own panes, so switching is instant and keeps folders, scroll positions and selections.
- **Opening.** Use "+", the Workspaces menu or Ctrl+Alt+1..9. Ctrl+Alt+PageDown/PageUp switches.
- **Saving.** An amber dot marks unsaved changes; Ctrl+S saves (an unsaved workspace asks for a name).
- **Right-click a tab** to rename it, save as, revert or close. Renaming a saved workspace renames its file; naming an unsaved one saves it.
- **Restarts.** Open workspaces, unsaved changes included, come back after a restart.
- **Manage.** Workspaces > Manage Saved Workspaces renames, deletes, exports and imports, and picks the one that opens at startup.
- **Files.** Saved workspaces live in `<config dir>/workspaces/*.qcl` (older versions used `configs/`, which is moved on first start). `quadcommander --layout NAME` opens one by name.

## Command line

```
quadcommander [paths...] [--layout FILE] [--new-instance] [--portable] [--safe-mode] [--version] [--self-test]
```

Paths open in panes in order. A `portable.flag` file next to the executable (or `--portable`) keeps settings in `data/`.

## Keyboard shortcuts

Ctrl is Cmd on macOS. Every shortcut is editable in Settings > Shortcuts, which can also reset one or all of them and export or import a profile. F1 lists everything, grouped and searchable.

**Panes and navigation**

| Keys | Action |
| --- | --- |
| Tab / Shift+Tab | Switch panes |
| Ctrl+1..4 | Focus a pane |
| Arrows, Enter | Move, open |
| Backspace | Up one folder |
| Alt+Left / Alt+Right | History back / forward |
| Ctrl+L | Address bar |
| Ctrl+M | Maximize pane |
| F3 | Preview |

**Tabs and workspaces**

| Keys | Action |
| --- | --- |
| Ctrl+T / Ctrl+W | New tab / close tab |
| Ctrl+Shift+T | Reopen closed tab |
| Ctrl+Tab / Ctrl+Shift+Tab | Next / previous tab |
| Ctrl+S | Save workspace |
| Ctrl+Alt+S | Save workspace as |
| Ctrl+Alt+1..9 | Open the n-th saved workspace |
| Ctrl+Alt+PageDown / PageUp | Next / previous workspace |

**Files**

| Keys | Action |
| --- | --- |
| F2 | Rename |
| F5 / F6 | Copy / move to the other pane |
| F7 | New folder |
| Delete | Move to trash |
| Shift+Delete | Delete permanently |
| Ctrl+C / Ctrl+X / Ctrl+V | Clipboard |
| Ctrl+Z | Undo |
| Ctrl+A | Select all |
| Ctrl+F | Search |
| Ctrl+H | Show hidden files |
| Alt+Enter | Properties |
| Alt+Shift+Enter | Folder sizes |

**Terminal**

| Keys | Action |
| --- | --- |
| F4 | Show or hide the integrated terminal in the active pane |
| Ctrl+Alt+T | New terminal tab in this folder |
| F9 | Open an external terminal here |

The arrow beside "+ New tab" in the terminal opens PowerShell, Command Prompt, any WSL distribution or another Windows Terminal profile on Windows, or another shell from `/etc/shells` elsewhere.

**Mouse**

- Drag a tab onto another pane's tab bar to move it there.
- Closing a pane's last tab closes the pane (the layout shrinks).
- Double-click a tab, or the empty tab bar, to duplicate it.
- Drop folders on a pane's tab bar to open them as new tabs (between tabs or after the last one).
- Drop on the middle of a tab to copy into that tab's folder (Shift moves).
- Right-click a folder tab for Open Terminal, close, duplicate, lock and dock options.

## Architecture

- `qc_core` (no wx): directory model, sorting, filters, `PaneModel`, file-operation planner/executor/queue/undo, settings, session, workspaces, favorites, colour rules, search, batch rename, terminal screen emulation, thread pool, logging interface.
- `qc_platform`: `IPlatform` per OS (volumes, trash, launching, attributes, fast copy, clipboard formats), pseudo terminals (ConPTY on Windows, a pty elsewhere), plus a fake for tests.
- `qc_ui`: pane panel, views, address bar, tree, terminal, dialogs. `qc_app`: frame, command registry, settings, session, CLI, IPC.
- All menus, toolbar, context menus and shortcuts dispatch through one `CommandRegistry`.

### Threading

- One bounded pool for listing, search, sizes and thumbnails, and one for file operations.
- Every async request carries a generation token; stale results are dropped.
- Results reach the UI via `CallAfter`.
- No blocking filesystem call is made on the UI thread, except inside modal, user-initiated dialogs (properties attributes) and the wx MIME icon lookup (see `docs/DECISIONS.md`).

### Memory design

- Entries are 40-byte structs with names in a per-listing arena and interned extensions.
- Display strings are formatted lazily into a small bounded cache.
- The details view is a virtual list control.
- Icons are cached by extension with a cap; thumbnails use a byte-capped LRU.
- Selection is tracked by name, not row.
