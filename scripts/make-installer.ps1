# Packages the native Visual C++ build (dist\win\quadcommander.exe, static runtime) into an Inno Setup
# installer (dist\installer). Only MSVC builds are shipped; the MinGW cross-build is for testing.
#   .\scripts\make-installer.ps1                       # builds dist\win first if it is missing
#   .\scripts\make-installer.ps1 -Rebuild              # always rebuild the exe first
#   .\scripts\make-installer.ps1 -Version 1.2.0
#   .\scripts\make-installer.ps1 -NoPause              # for automation: do not wait for a key at the end
# The window always waits for a key press before closing, whether the build succeeded or failed.
param(
    [string]$Version,
    [switch]$Rebuild,
    [switch]$NoPause
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$exitCode = 0

function Wait-ForKey {
    if ($NoPause) { return }
    try {
        Write-Host ""
        Write-Host "Press any key to close..." -NoNewline
        [void]$Host.UI.RawUI.ReadKey("NoEcho,IncludeKeyDown")
        Write-Host ""
    } catch {
        # No interactive console (redirected input): nothing to wait for.
    }
}

try {
    # 1. The exe to ship: the native MSVC build.
    $Exe = "$root\dist\win\quadcommander.exe"
    if ($Rebuild -or -not (Test-Path $Exe)) {
        Write-Host "Building the Visual C++ release first ..."
        & "$PSScriptRoot\build-release.ps1" -NoPause
        if ($LASTEXITCODE) { throw "The Visual C++ build failed (see the output above); nothing was packaged." }
    }
    if (-not (Test-Path $Exe)) { throw "$Exe was not produced." }
    $Exe = (Resolve-Path $Exe).Path
    Write-Host "Packaging: $Exe"

    # 2. The version, from CMakeLists.txt unless given.
    if (-not $Version) {
        $m = Select-String -Path "$root\CMakeLists.txt" -Pattern 'project\(QuadCommander VERSION ([0-9.]+)' | Select-Object -First 1
        if (-not $m) { throw "Cannot read the version from CMakeLists.txt; pass -Version." }
        $Version = $m.Matches[0].Groups[1].Value
    }

    # 3. Inno Setup's compiler: PATH, then the usual per-machine and per-user install folders.
    $iscc = (Get-Command iscc -ErrorAction SilentlyContinue).Source
    if (-not $iscc) {
        $iscc = @(
            "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
            "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
            "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe"
        ) | Where-Object { Test-Path $_ } | Select-Object -First 1
    }
    if (-not $iscc) { throw "Inno Setup 6 (ISCC.exe) not found. Install it from https://jrsoftware.org/isinfo.php" }
    Write-Host "Inno Setup: $iscc"

    # 4. Warn if the exe is not self-contained (the static MSVC build imports only Windows system DLLs).
    $text = [System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($Exe))
    foreach ($dll in 'VCRUNTIME140', 'MSVCP140', 'wxmsw') {
        if ($text.Contains($dll)) { Write-Warning "The exe references ${dll}: it is not fully statically linked." }
    }

    New-Item -ItemType Directory -Force "$root\dist\installer" | Out-Null
    & $iscc "/DAppVersion=$Version" "/DSourceExe=$Exe" "$root\packaging\windows\quadcommander.iss"
    if ($LASTEXITCODE) { throw "ISCC failed (exit code $LASTEXITCODE); see the compiler output above." }

    $out = Get-Item "$root\dist\installer\QuadCommander-$Version-setup.exe"
    Write-Host ""
    Write-Host ("SUCCESS: {0} ({1:N1} MB)" -f $out.FullName, ($out.Length / 1MB)) -ForegroundColor Green
} catch {
    Write-Host ""
    Write-Host "ERROR: $($_.Exception.Message)" -ForegroundColor Red
    $exitCode = 1
} finally {
    Wait-ForKey
}
exit $exitCode
