@echo off
rem Native Windows (MSVC) release build. Works from any prompt: it finds Visual Studio and sets up vcpkg + wxWidgets itself.
rem Waits for a key before closing, on success and on failure. Output: dist\win\quadcommander.exe
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\build-release.ps1" %*
