@echo off
rem Double-click friendly wrapper: builds the Inno Setup installer from the native Visual C++ build (dist\win) (see scripts\make-installer.ps1).
rem The PowerShell script waits for a key press before the window closes, on success and on failure.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\make-installer.ps1" %*
