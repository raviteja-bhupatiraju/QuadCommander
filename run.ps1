# Runs Quad Commander on Windows. Extra arguments are passed through, e.g.  .\run.ps1 C:\Users C:\Temp
# Runs the native Visual C++ build (dist\win), building it first if it does not exist yet.
$root = $PSScriptRoot
$exe = "$root\dist\win\quadcommander.exe"
if (-not (Test-Path $exe)) {
    & "$root\scripts\build-release.ps1" -NoPause
    if ($LASTEXITCODE -or -not (Test-Path $exe)) { Write-Error "The Visual C++ build failed; see the output above."; exit 1 }
}
& $exe @args
