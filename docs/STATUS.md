# Feature status
done = implemented, compiled and exercised by tests or the self-test on Linux/GTK3; partial = works with noted gaps;
untested = compiled but never run (needs a human or another OS); not started.
Windows and macOS: **not compiled** unless stated; their sources are written but unverified.

| Area | Feature | Status |
|---|---|---|
| Layout | 1-4 panes, all layouts, nested splitters, persisted fractions | done |
| Layout | Resizable splitters, active highlight, double-click equalize | done (double-click untested interactively) |
| Layout | Independent per-pane state | done |
| Layout | Save/restore session (layout, paths, tabs, pane splitters, tree width/visibility, preview, terminal height) | done (a real mouse drag of a sash was verified on Windows) |
| Layout | Maximize/restore, hide pane (via smaller layout) | done |
| Layout | Swap panes, open in other pane, synchronized navigation | done (sync untested) |
| Layout | Layout buttons on the toolbar (Q-Dir style, current one pressed) | done |
| Layout | Saved workspaces: save/open/rename/delete/export/import, quick switch (menu, Ctrl+Alt+1..9, tabs), startup workspace, `--layout NAME` | done (store unit-tested, switch self-tested; dialogs untested interactively) |
| Layout | Several workspaces open at once as tabs, each with its own live panes (instant switching) (switching keeps unsaved changes; reopened after a restart); "+" opens another, right-click: save, save as, revert, close | done (model unit-tested; self-tested on Linux and Windows/Wine; real clicks on Linux) |
| Layout | Workspaces and sessions keep the tabs docked side by side inside a pane, each folder tab's terminals (restarted in its folder when the tab is first shown) and the icon size | done on Linux (round trips self-tested, real GUI); Windows compiled, ConPTY restart not run here; per-pane tree mode is not saved because it is not implemented |
| Window | Dragging the window to a screen of another scale holds the DPI change until it is dropped | written for Windows; compiled with MinGW and MSVC, **not run on a multi-monitor setup** |
| Layout | Unsaved-changes tracking against the saved workspace file (survives restarts; prompts before closing a changed tab, and on exit when the startup workspace would replace it) | done (self-tested) |
| Layout | Rename a workspace from its tab (right-click > Rename); naming an unsaved one saves it | done (self-tested; real right-click on Linux) |
| Layout | Windows: menus, workspace tabs and window buttons in the title bar (Settings > Appearance; safe mode uses the normal frame) | written; layout, menus and shortcuts checked (Linux with `QC_FORCE_TITLE_BAR=1`, Windows build under Wine with the caption kept); **the caption removal itself is unverified on real Windows** (Wine maps the caption to a window manager) |
| Layout | Layout files (export/import), `--layout FILE` | done (round trip tested; file dialogs untested) |
| Browse | Address bar, breadcrumbs, sibling dropdown, autocomplete, ~/env expansion | done (dropdown/completion untested interactively) |
| Browse | Back/forward/up/refresh, history dropdown, mouse back/forward | done (mouse buttons untested) |
| Browse | Volume selector with free space, updates on mount change | done (5 s polling) |
| Browse | Pane status line (items, selection, free space, filter) | done |
| Browse | Tabs: open/close/reorder/duplicate/lock/reopen/middle-click | done (middle-click on Windows was not wired for the native list until now; untested by hand) |
| Browse | Dock a folder tab beside another inside one pane (drag the tab to the pane edge, or Dock Right/Left/Below/Above in the tab menu) | done for the running session; the side-by-side arrangement is not saved across restarts (wxWidgets has no simple API for it) |
| Browse | Folder tree, lazy, shared and following the active pane | done |
| Browse | Tree per pane mode | not started |
| Browse | Per-folder view memory (capped) | done |
| Views | Details: sortable/resizable/hideable columns | done |
| Views | Column drag-reorder in the header | partial (order set in Settings; header drag not wired) |
| Views | Natural sort, folders first, hidden/system toggle, case rules | done (Windows hidden/system attributes are read since the native listing; before, the toggle had no effect there) |
| Views | Quick filter text/wildcard/regex with inline error | done |
| Views | Colour rules incl. dark-mode contrast | done |
| Views | List, icon, thumbnail views (virtual grid), Ctrl+wheel zoom | done (thumbnails untested with real images) |
| Views | Folder sizes in the size column, on demand (View > Calculate Folder Sizes, Alt+Shift+Enter; selected folders or all), sortable, kept across refreshes | done (model unit-tested, command self-tested on Linux and Windows/Wine) |
| Views | Per-folder highlight colours (P3) | not started |
| Created column | Creation time in the list | done (Linux statx birth time where the filesystem records it, macOS birth time, Windows creation time) |
| Selection | Multi-select, all, invert, type-ahead, by pattern, by extension | done |
| Clipboard | Copy/cut/paste with OS interop (GNOME format, Windows drop effect, mac Move Here) | done on Linux logic; OS interop untested |
| Clipboard | Copy path/name/folder path | done |
| Ops | Copy/move/delete(trash)/permanent/rename/new folder/new file | done |
| Ops | F5/F6 to other pane, target picker | done |
| Ops | Conflict dialog with all resolutions and apply-to-all | done (dialog untested interactively; engine tested) |
| Ops | Queue, progress, speed/ETA, cancel, pause/resume, retry | done |
| Ops | Timestamps/permissions, symlink handling, fast copy | done |
| Ops | Drag and drop between panes/tabs/tree/OS | untested (compiled) except the tab bar (below) |
| Browse | Drag a tab onto another pane's tab bar to move it there (at the drop position; folder, view, sort and filter go with it) | done (real drag with xdotool on Linux; model path self-tested on Linux and Windows/Wine) |
| Browse | Closing a pane's last tab closes the pane: the next smaller layout, neighbours take the space (`layout_without`); a single pane keeps its last tab | done (unit-tested mapping for every layout; × click and self-test) |
| Browse | Double-click a tab to duplicate it; double-click the empty tab bar to duplicate the current tab | done (real double-clicks on Linux) |
| Browse | Drop folders on the tab bar: tab edges or empty strip open each folder as a new tab at that spot (accent bar shows where); the middle of a tab copies into its folder (Shift moves; the tab is outlined) | done (real drags with xdotool on Linux/Xvfb: new tab opened, copy-into reached the conflict dialog) |
| Ops | Batch rename with live preview and collision check | done (dialog untested interactively); case-insensitive collisions on Windows/macOS, never overwrites, all-or-nothing with rollback, one undo step |
| Ops | Undo rename/move/new folder | done |
| Ops | Create symlink / hardlink | done (untested in UI) |
| Ops | File watching (visible tabs, debounced, fallback indicator) | done (watcher active in self-test; refresh path untested) |
| Navigate | Quick access, favorites bar/menu/manager, recent | done |
| Navigate | Search by name/size/date/content in a tab | done |
| Navigate | Properties (recursive size on worker) | done |
| Navigate | Open external terminal (F9), open default | done (terminal override via `QC_TERMINAL`) |
| Navigate | Open with: applications discovered from the system (Windows shell handlers, freedesktop entries), choose-application and custom command | done (Windows list verified for .txt/.png; Linux parsing unit-tested) |
| Navigate | Integrated terminal (F4): drawn by the app over a pseudo terminal (ConPTY on Windows, a pty on Linux/macOS), inside the pane it was opened from, one set per folder tab; colours (16/256/true colour), Unicode incl. wide characters, scrollback, selection, copy/paste, Ctrl+wheel font size, full-screen programs (alternate screen); shells from Windows Terminal's profiles plus WSL distributions (Windows) or /etc/shells; folder tabs with terminals show a terminal icon; font from the setting / the profile / an installed Nerd Font, Powerline separators drawn by the app (checked on Linux with a Nerd Font installed); start-up timing in the log | screen and keys unit-tested; pty integration-tested on Linux; on Linux driven by hand with real keys (F4, typing, colours, Unicode, Ctrl+D, tab and pane switching, less) and self-tested; Windows (ConPTY) compiled with MinGW and MSVC, **not run here** (Wine has no ConPTY) |
| Navigate | Export CSV/TXT/HTML, print | done / print untested |
| Navigate | Preview panel (text, images) | done; only regular files are read (FIFOs and devices show a note), text capped at 64 KB, images at 64 MB |
| Navigate | Windows Explorer shell menu (P3) | not started |
| App | Command line options | done |
| App | Error handling, missing path -> nearest parent | done |
| App | Rotating log file with verbosity | done |
| App | Single instance with path forwarding | untested (compiled) |
| App | Crash-safe settings/session writes, autosave | done |
| Settings | INI settings, schema version, migration, portable mode | done |
| Settings | Settings dialog (layout, startup, columns, colours, shortcuts, theme, font, prompts, import/export) | untested interactively |
| Help | Keyboard shortcut reference (F1): grouped by area in three columns, with a filter field | done (screenshot on Linux) |
| Settings | Theme and log verbosity apply when the Settings dialog is accepted; safe mode never writes settings or favorites back | done (untested interactively) |
| Settings | Dark/light/system theme | partial (wxWidgets 3.3 only; 3.2 follows the system) |
| Polish | High-DPI SVG icons, per-monitor DPI manifest | done (Linux only verified; dark fringes on list/tree icons fixed) |
| Polish | Flat tabs with accent bar, framed active pane, quick filter in the navigation row, modern tree style | done (Linux GTK light/dark and Windows build under Wine checked by screenshot) |
| Polish | Localization hooks (strings wrapped, wxTranslations) | done (English only) |
| Polish | Accessibility for custom views (`wxAccessible`, Windows only) | not started |
| Platform | Linux backend | done and tested |
| Platform | Windows backend (IFileOperation trash, CopyFileEx, shell icons) | written, syntax-checked with MinGW only, never run |
| Platform | macOS backend | written, never compiled |
| Quality | Core unit + integration tests, ASan/UBSan/TSan clean | done |
| Quality | `--self-test` GUI smoke test | done |
| Quality | `qc_bench` | done |
| CI/Pack | GitHub Actions (Linux, sanitizers, macOS, Windows) | written, never run |
| CI/Pack | Windows Inno Setup installer from the static exe | done (built, silent install/uninstall tested on Windows) |
| CI/Pack | Linux packages: .deb, .rpm, AppImage (`scripts/package-linux.sh`) | built on Arch; deb contents/depends and rpm requires inspected, AppImage starts (`--version`); not installed on Debian or Fedora |
| CI/Pack | macOS bundle/dmg target | written, never run |
