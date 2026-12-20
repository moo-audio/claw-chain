# build.ps1 - build Claw Chain for standalone MPCs + MPC desktop (Windows/macOS), then test it.
#
#   .\scripts\build.ps1                 build everything, run host_sim + the two-instance link test
#   .\scripts\build.ps1 -Install        ...and install into the MPC software on this computer
#   .\scripts\build.ps1 -Package        ...and make a zip for sharing
#
# The SDK is the git submodule in .\sdk (git submodule update --init), or the folder in $env:MPC_SDK.
param([switch]$Install, [switch]$Package, [switch]$ThisPlatformOnly)
$ErrorActionPreference = "Stop"

$Root = Split-Path -Parent $PSScriptRoot
$Sdk = if ($env:MPC_SDK) { $env:MPC_SDK } else { Join-Path $Root "sdk" }
if (-not (Test-Path (Join-Path $Sdk "tools\build.py"))) {
    throw "MPC Plugin SDK not found in $Sdk. Run: git submodule update --init   (or set MPC_SDK)"
}

# From here on only native programs run, and each one's exit code is checked. Windows PowerShell 5.1 turns anything
# a native program writes to stderr into an error record, which "Stop" makes fatal even when the program succeeded
# (git apply --check, compiler notes), so errors are not made fatal past this point.
$ErrorActionPreference = "Continue"

# Python: the py launcher if present (the 'python' alias on Windows is often the Store stub).
$Py = if (Get-Command py -ErrorAction SilentlyContinue) { "py" } else { "python" }

# SDK 1.2's host simulator does not compile on Windows (POSIX getline); without it the build cannot generate the
# touch UI. Apply our small fix once (skipped if already applied or fixed upstream).
$Patch = Join-Path $Root "patches\sdk-host-sim-windows-getline.patch"
Push-Location $Sdk
try {
    git apply --check $Patch 2>&1 | Out-Null
    if ($LASTEXITCODE -eq 0) {
        git apply $Patch
        if ($LASTEXITCODE -ne 0) { throw "could not apply $Patch" }
        Write-Host "Applied $Patch to the SDK"
    }
} finally { Pop-Location }

$platforms = if ($ThisPlatformOnly) { @("--desktop-platforms", "this") } else { @() }
& $Py (Join-Path $Sdk "tools\build.py") $Root --desktop @platforms
if ($LASTEXITCODE -ne 0) { throw "build failed" }

$Dll = Join-Path $Root "build\native\claw-chain.dll"
& (Join-Path $Sdk ".sdk-tools\host_sim.exe") $Dll test --seconds 3 --wav (Join-Path $Root "build\test.wav")
if ($LASTEXITCODE -ne 0) { throw "host_sim test failed" }

# Two instances in one process: Source -> Target over the shared link.
$Zig = Join-Path $Sdk ".sdk-tools\zigenv\Scripts\python.exe"
$Exe = Join-Path $Root "build\link_test.exe"
& $Zig -m ziglang c++ -std=c++17 -O2 "-I$Sdk\framework" -target x86_64-windows-gnu (Join-Path $Root "tests\link_test.cpp") -o $Exe
if ($LASTEXITCODE -ne 0) { throw "link test build failed" }
& $Exe $Dll
if ($LASTEXITCODE -ne 0) { throw "link test failed" }

if ($Install) {
    & $Py (Join-Path $Sdk "tools\mpc_local.py") install $Root
    if ($LASTEXITCODE -ne 0) { throw "install failed" }
}
if ($Package) {
    & $Py (Join-Path $Sdk "tools\package.py") $Root
    if ($LASTEXITCODE -ne 0) { throw "package failed" }
}
