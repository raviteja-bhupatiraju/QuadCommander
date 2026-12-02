# Optimized native Windows build with MSVC (static runtime, fat LTO) into dist\win.
#   .\scripts\build-release.ps1                 # first run also sets up vcpkg + wxWidgets (about 15 minutes)
#   .\scripts\build-release.ps1 -NativeCpu      # also use AVX2 (the result will not run on older CPUs)
#   .\scripts\build-release.ps1 -NoPause        # for automation
# Works from any PowerShell: it finds Visual Studio and loads its environment itself.
# wxWidgets comes from vcpkg (x64-windows-static): $env:VCPKG_ROOT or -Vcpkg <dir> if you have one,
# otherwise vcpkg is cloned to %LOCALAPPDATA%\QuadCommander\vcpkg (needs git).
# The window always waits for a key press before closing, on success and on failure.
param(
    [switch]$NativeCpu,
    [switch]$NoPause,
    [string]$Vcpkg = $env:VCPKG_ROOT
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$triplet = 'x64-windows-static'
$exitCode = 0

function Wait-ForKey {
    if ($NoPause) { return }
    try {
        Write-Host ""
        Write-Host "Press any key to close..." -NoNewline
        [void]$Host.UI.RawUI.ReadKey("NoEcho,IncludeKeyDown")
        Write-Host ""
    } catch { }
}

# Runs a native command and stops the script if it fails.
function Invoke-Checked([string]$what, [scriptblock]$command) {
    & $command
    if ($LASTEXITCODE) { throw "$what failed (exit code $LASTEXITCODE); see the output above." }
}

# Only one build at a time: two copies would fight over the vcpkg folder and the build directory.
$mutex = New-Object System.Threading.Mutex($false, "Local\QuadCommanderBuildRelease")
$haveMutex = $false

try {
    $haveMutex = $mutex.WaitOne(0)
    if (-not $haveMutex) { throw "Another build-release.ps1 is already running (maybe in another window). Wait for it to finish, then run this again." }

    # 1. Visual Studio's compiler environment (cl, link, cmake, ninja), whatever shell we were started from.
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { throw "Visual Studio is not installed (vswhere.exe missing). Install the 'Build Tools for Visual Studio' with the C++ workload." }
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw "No Visual Studio with the 'C++ x64 build tools' component was found." }
    $vcvars = "$vs\VC\Auxiliary\Build\vcvars64.bat"
    if (-not (Test-Path $vcvars)) { throw "vcvars64.bat not found in $vs" }
    Write-Host "Visual Studio: $vs"
    cmd /c "`"$vcvars`" >nul 2>&1 && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "Env:$($Matches[1])" -Value $Matches[2] }
    }
    if (-not (Get-Command cl -ErrorAction SilentlyContinue)) { throw "cl.exe is not available after loading $vcvars" }
    foreach ($tool in 'cmake', 'ninja') {
        if (-not (Get-Command $tool -ErrorAction SilentlyContinue)) { throw "$tool not found. Install it, or add the 'C++ CMake tools for Windows' component to Visual Studio." }
    }

    # 2. vcpkg with static wxWidgets.
    if (-not $Vcpkg) { $Vcpkg = "$env:LOCALAPPDATA\QuadCommander\vcpkg" }
    if (-not (Test-Path "$Vcpkg\vcpkg.exe")) {
        if (-not (Get-Command git -ErrorAction SilentlyContinue)) { throw "git is needed to fetch vcpkg (or point -Vcpkg / VCPKG_ROOT at an existing vcpkg)." }
        Write-Host "Setting up vcpkg in $Vcpkg ..."
        New-Item -ItemType Directory -Force (Split-Path $Vcpkg) | Out-Null
        Invoke-Checked "git clone vcpkg" { git clone --depth 1 https://github.com/microsoft/vcpkg.git $Vcpkg }
        Invoke-Checked "vcpkg bootstrap" { & "$Vcpkg\bootstrap-vcpkg.bat" -disableMetrics }
    }
    if (-not (Test-Path "$Vcpkg\installed\$triplet\share\wxwidgets\wxWidgetsConfig.cmake")) {
        Write-Host "Installing wxWidgets ($triplet) with vcpkg; this takes a while the first time ..."
        Invoke-Checked "vcpkg install wxwidgets" { & "$Vcpkg\vcpkg.exe" install "wxwidgets:$triplet" --disable-metrics }
    }

    # 3. Configure and build with cl (not whatever compiler happens to be first on PATH).
    $flags = '/O2 /utf-8'
    if ($NativeCpu) { $flags += ' /arch:AVX2' }
    $build = "$root\build\win-release"
    Invoke-Checked "CMake configure" {
        cmake --fresh -S $root -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release `
            -DCMAKE_CXX_COMPILER=cl `
            -DCMAKE_TOOLCHAIN_FILE="$Vcpkg\scripts\buildsystems\vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=$triplet -DwxWidgets_DIR="$Vcpkg\installed\$triplet\share\wxwidgets" -DNanoSVG_DIR="$Vcpkg\installed\$triplet\share\nanosvg" `
            -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded -DCMAKE_INTERPROCEDURAL_OPTIMIZATION=ON `
            -DCMAKE_CXX_FLAGS_RELEASE="$flags" -DQC_BUILD_TESTS=OFF -DQC_STATIC_WX=ON
    }
    Invoke-Checked "Build" { cmake --build $build }
    $built = "$build\src\app\quadcommander.exe"
    if (-not (Test-Path $built)) { throw "The build finished without producing quadcommander.exe (wxWidgets was probably not found by CMake)." }

    # 4. Publish.
    $dist = "$root\dist\win"
    New-Item -ItemType Directory -Force $dist | Out-Null
    $target = "$dist\quadcommander.exe"
    $old = "$dist\quadcommander.old.exe"
    Remove-Item $old -Force -ErrorAction SilentlyContinue   # left by an earlier run; still in use is fine
    $wasRunning = $false
    try {
        Copy-Item $built $target -Force -ErrorAction Stop
    } catch {
        # Quad Commander is running from dist\win. Windows will not overwrite a running program but
        # does let it be renamed: move it aside and put the new build in its place.
        if (Test-Path $old) { throw "dist\win\quadcommander.exe and quadcommander.old.exe are both in use. Close Quad Commander and run this again." }
        Rename-Item $target "quadcommander.old.exe" -ErrorAction Stop
        Copy-Item $built $target -Force -ErrorAction Stop
        $wasRunning = $true
    }
    $exe = Get-Item $target
    Write-Host ""
    Write-Host ("SUCCESS: {0} ({1:N1} MB)" -f $exe.FullName, ($exe.Length / 1MB)) -ForegroundColor Green
    if ($wasRunning) {
        Write-Host "Quad Commander was running from dist\win: restart it to use the new build." -ForegroundColor Yellow
    }
    & $exe.FullName --version
} catch {
    Write-Host ""
    Write-Host "ERROR: $($_.Exception.Message)" -ForegroundColor Red
    $exitCode = 1
} finally {
    if ($haveMutex) { $mutex.ReleaseMutex() }
    Wait-ForKey
}
exit $exitCode
