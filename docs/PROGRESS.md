# Progress

All seven milestones were built in one session; status of each feature is in `docs/STATUS.md`.

| Milestone | State |
|---|---|
| 1 Core (model, sort, filter, pool, MemFs, bench) | done; `qc_bench` 100k: first rows 0.7 ms, enumerate+sort 207 ms |
| 2 Single pane (details view, nav, address bar, icons, status) | done on Linux/GTK3 |
| 3 Multi-pane (layouts, splitters, highlight, session) | done; self-test cycles all layouts |
| 4 File operations (engine, queue, conflicts, trash, clipboard, DnD) | done; engine integration-tested, dialogs/DnD not exercised by hand |
| 5 Browsing extras (tabs, tree, favorites, colours, watching, view memory) | done except per-pane tree mode |
| 6 Tools (search, properties, batch rename, grid views, export/print, preview) | done except folder sizes |
| 7 Polish (settings, shortcuts, theming, single instance, self-test, CI, packaging) | done; CI and packaging never run |

## Verified here (Linux, WSL2, GCC 16.2, wxWidgets 3.2.12 GTK3)
- Debug, ASan+UBSan, TSan and Release builds; `ctest` (core 127 cases, platform 59 cases) passes in all sanitizer modes.
- `scripts/run-self-test.sh`: all GUI checks pass (layouts, copy, move, undo, new folder, rename, delete, tabs, filter,
  regex error, sort, selection, view modes, session round trip, missing-path fallback).
- Idle memory, four panes on a 1,000-entry folder, release build, private Xvfb, `scripts/measure-memory.sh`:
  VmRSS 76 MB = 21 MB private heap (RssAnon) + 51 MB shared GTK/wx library pages (RssFile); PSS 65 MB.
  The 50 MB budget is **not met** if shared toolkit pages are counted, and is met for private memory.
- Cold start with a restored session was not measured. No UI-stall measurement beyond the benchmark was made.

## Not verified
Windows and macOS builds, CI workflows, installers, drag and drop, clipboard interop with other apps, print preview,
interactive dialogs (conflict, settings, batch rename), multi-monitor DPI.

## Next
Run CI on all three OSes and fix the first Windows/macOS compile errors; hand-test the items above; add per-pane tree and header drag-reorder.

## Testing policy
- Unit tests: `ctest --preset debug` (targeted runs via doctest name filters while developing).
- GUI self-test, Linux: `scripts/run-self-test.sh` (private Xvfb, nothing appears on screen).
- GUI self-test, Windows build: `scripts/gui-test-dn1.sh` (cross-built exe under Wine on dn1). It is not run on a Windows desktop unless requested.
- Native MSVC build: `build.cmd` / `scripts/build-release.ps1` (compile only; vcpkg + static wxWidgets on first run).
