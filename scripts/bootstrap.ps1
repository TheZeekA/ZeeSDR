# SPDX-License-Identifier: GPL-3.0-or-later
# Idempotent toolchain bootstrap for ZeeSDR (Windows 11). Tools already installed are detected and skipped.
param([string]$VcpkgRoot = 'C:\dev\vcpkg')
$ErrorActionPreference = 'Stop'

function Fail($msg) { Write-Host "bootstrap: $msg" -ForegroundColor Red; exit 1 }
function Refresh-Path {
    $env:Path = [Environment]::GetEnvironmentVariable('Path','Machine') + ';' + [Environment]::GetEnvironmentVariable('Path','User')
}
function Have($cmd) { [bool](Get-Command $cmd -ErrorAction SilentlyContinue) }
function Winget-Install($id) {
    Write-Host "winget install $id"
    winget install --id $id -e --accept-package-agreements --accept-source-agreements --silent
    # 0x8A15002B (no applicable upgrade) / 0x8A150061 (already installed) are not failures
    if ($LASTEXITCODE -ne 0 -and $LASTEXITCODE -ne -1978335189 -and $LASTEXITCODE -ne -1978335135) {
        Fail "winget install $id failed (exit $LASTEXITCODE)"
    }
    Refresh-Path
}

Refresh-Path   # pick up tools installed since this shell started
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { Fail 'vswhere.exe not found; install Visual Studio 2022 Build Tools first' }

if (-not (Have cmake))  { Winget-Install 'Kitware.CMake' }
if (-not (Have ninja))  { Winget-Install 'Ninja-build.Ninja' }
$hasSdk10 = (Have dotnet) -and [bool]((dotnet --list-sdks 2>$null) -match "^10\.")
if (-not $hasSdk10) { Winget-Install "Microsoft.DotNet.SDK.10" }
Refresh-Path

# VC++ workload: look for a Build Tools / VS install that already has the x64 toolset.
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if ($LASTEXITCODE -ne 0) { Fail "vswhere failed (exit $LASTEXITCODE)" }
$hasSdk = Test-Path 'C:\Program Files (x86)\Windows Kits\10\Include\10.0.26100.0'
if (-not ($vs -and $hasSdk)) {
    $base = & $vswhere -latest -products * -property installationPath
    if ($LASTEXITCODE -ne 0 -or -not $base) { Fail 'no Visual Studio 2022 installation found by vswhere' }
    $setup = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\setup.exe"
    $vsArgs = @('modify','--installPath',"`"$base`"",
        '--add','Microsoft.VisualStudio.Workload.VCTools',
        '--add','Microsoft.VisualStudio.Component.Windows11SDK.26100',
        '--includeRecommended','--passive','--norestart','--wait')
    Write-Host 'Modifying VS Build Tools (UAC prompt expected)'
    $p = Start-Process -FilePath $setup -ArgumentList $vsArgs -Verb RunAs -Wait -PassThru
    if ($p.ExitCode -ne 0 -and $p.ExitCode -ne 3010) { Fail "VS installer failed (exit $($p.ExitCode))" }
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { Fail 'VC++ tools still not found after VS installer ran' }
}

# vcpkg
if (-not (Test-Path "$VcpkgRoot\.git")) {
    New-Item -ItemType Directory -Force (Split-Path -Parent $VcpkgRoot) | Out-Null
    git clone https://github.com/microsoft/vcpkg.git $VcpkgRoot
    if ($LASTEXITCODE -ne 0) { Fail "git clone of vcpkg failed (exit $LASTEXITCODE)" }
}
if (-not (Test-Path "$VcpkgRoot\vcpkg.exe")) {
    & "$VcpkgRoot\bootstrap-vcpkg.bat" -disableMetrics
    if ($LASTEXITCODE -ne 0) { Fail "bootstrap-vcpkg failed (exit $LASTEXITCODE)" }
}
if ([Environment]::GetEnvironmentVariable('VCPKG_ROOT','User') -ne $VcpkgRoot) {
    [Environment]::SetEnvironmentVariable('VCPKG_ROOT', $VcpkgRoot, 'User')
}
$env:VCPKG_ROOT = $VcpkgRoot

# Versions
Write-Host '--- versions ---'
# Capture each tool's output and check its exit code before piping: Select-Object -First stops the pipeline early,
# which can leave $LASTEXITCODE unset or stale.
$out = @(cmake --version)
if ($LASTEXITCODE -ne 0) { Fail 'cmake --version failed' }
Write-Host $out[0]
$out = @(ninja --version)
if ($LASTEXITCODE -ne 0) { Fail 'ninja --version failed' }
Write-Host ("ninja " + $out[0])
$cl = Get-ChildItem "$vs\VC\Tools\MSVC\*\bin\Hostx64\x64\cl.exe" | Select-Object -Last 1
if (-not $cl) { Fail "cl.exe not found under $vs" }
$out = @(& cmd /c "`"$($cl.FullName)`" 2>&1")  # cl without arguments prints its banner and exits non-zero
Write-Host ("cl " + $out[0])
$out = @(dotnet --version)
if ($LASTEXITCODE -ne 0) { Fail 'dotnet --version failed' }
Write-Host ("dotnet " + $out[0])
$out = @(& "$VcpkgRoot\vcpkg.exe" version)
if ($LASTEXITCODE -ne 0) { Fail 'vcpkg version failed' }
Write-Host $out[0]
exit 0
