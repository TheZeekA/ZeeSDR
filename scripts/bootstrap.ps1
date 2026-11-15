# SPDX-License-Identifier: GPL-3.0-or-later
# Idempotent toolchain bootstrap for ZeeSDR (Windows 11).
$ErrorActionPreference = 'Stop'

function Refresh-Path {
    $env:Path = [Environment]::GetEnvironmentVariable('Path','Machine') + ';' + [Environment]::GetEnvironmentVariable('Path','User')
}
function Have($cmd) { [bool](Get-Command $cmd -ErrorAction SilentlyContinue) }
function Winget-Install($id) {
    Write-Host "winget install $id"
    winget install --id $id -e --accept-package-agreements --accept-source-agreements --silent
    # 0x8A15002B-style "already installed / no upgrade" codes are not failures
    Refresh-Path
}

$vs = 'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools'

if (-not (Have cmake))  { Winget-Install 'Kitware.CMake' }
if (-not (Have ninja))  { Winget-Install 'Ninja-build.Ninja' }
$hasSdk10 = (Have dotnet) -and [bool]((dotnet --list-sdks 2>$null) -match "^10\.")
if (-not $hasSdk10) { Winget-Install "Microsoft.DotNet.SDK.10" }
Refresh-Path

# VC++ workload for the existing VS 2022 Build Tools
$hasCl = Test-Path "$vs\VC\Tools\MSVC\*\bin\Hostx64\x64\cl.exe"
$hasSdk = Test-Path 'C:\Program Files (x86)\Windows Kits\10\Include\10.0.26100.0'
if (-not ($hasCl -and $hasSdk)) {
    $setup = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\setup.exe"
    $args = @('modify','--installPath',"`"$vs`"",
        '--add','Microsoft.VisualStudio.Workload.VCTools',
        '--add','Microsoft.VisualStudio.Component.Windows11SDK.26100',
        '--includeRecommended','--passive','--norestart','--wait')
    Write-Host 'Modifying VS Build Tools (UAC prompt expected)'
    Start-Process -FilePath $setup -ArgumentList $args -Verb RunAs -Wait
}

# vcpkg
$vcpkg = 'C:\dev\vcpkg'
if (-not (Test-Path "$vcpkg\.git")) {
    New-Item -ItemType Directory -Force 'C:\dev' | Out-Null
    git clone https://github.com/microsoft/vcpkg.git $vcpkg
}
if (-not (Test-Path "$vcpkg\vcpkg.exe")) { & "$vcpkg\bootstrap-vcpkg.bat" -disableMetrics }
if ([Environment]::GetEnvironmentVariable('VCPKG_ROOT','User') -ne $vcpkg) {
    [Environment]::SetEnvironmentVariable('VCPKG_ROOT', $vcpkg, 'User')
}
$env:VCPKG_ROOT = $vcpkg

# Versions
Write-Host '--- versions ---'
cmake --version | Select-Object -First 1
Write-Host ("ninja " + (ninja --version))
$cl = Get-ChildItem "$vs\VC\Tools\MSVC\*\bin\Hostx64\x64\cl.exe" | Select-Object -Last 1
Write-Host ("cl " + (& cmd /c "`"$cl`" 2>&1" | Select-Object -First 1))
Write-Host ("dotnet " + (dotnet --version))
& "$vcpkg\vcpkg.exe" version | Select-Object -First 1
