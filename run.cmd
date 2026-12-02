@echo off
rem Double-click friendly: runs Quad Commander (dist\win\quadcommander.exe, the native Visual C++ build),
rem building it first if it does not exist yet. Arguments are passed through. See run.ps1.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0run.ps1" %*
