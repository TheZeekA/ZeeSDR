# SPDX-License-Identifier: GPL-3.0-or-later
# Dot-source in each shell: . scripts/devshell.ps1
# Enters the MSVC x64 env, then puts standalone cmake/ninja/vcpkg ahead of the
# copies bundled with Visual Studio (which lack Ninja and are older).
# Throws (rather than exits) on failure, since this file is dot-sourced.
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw 'vswhere.exe not found; run scripts/bootstrap.ps1' }
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Visual Studio with VC++ tools not found; run scripts/bootstrap.ps1' }
# -ErrorAction Stop: a missing module or a failed dev shell must throw, not leave a half-set-up environment.
Import-Module "$vs\Common7\Tools\Microsoft.VisualStudio.DevShell.dll" -ErrorAction Stop
Enter-VsDevShell -VsInstallPath $vs -DevCmdArguments '-arch=x64' -SkipAutomaticLocation -ErrorAction Stop | Out-Null

$root = [Environment]::GetEnvironmentVariable('VCPKG_ROOT', 'User')
if (-not $root) { $root = 'C:\dev\vcpkg' }
$env:VCPKG_ROOT = $root

# Standalone CMake: PATH first (skipping VS's bundled copy), then the registry install location.
$cmakeDir = $null
$cmd = Get-Command cmake -All -ErrorAction SilentlyContinue |
    Where-Object { $_.Source -notlike "$vs*" } | Select-Object -First 1
if ($cmd) { $cmakeDir = Split-Path -Parent $cmd.Source }
if (-not $cmakeDir) {
    $reg = Get-ItemProperty 'HKLM:\SOFTWARE\Kitware\CMake' -ErrorAction SilentlyContinue
    if ($reg -and $reg.InstallDir -and (Test-Path "$($reg.InstallDir)\bin\cmake.exe")) { $cmakeDir = "$($reg.InstallDir)\bin" }
}
if (-not $cmakeDir) { throw 'Standalone CMake not found (PATH or HKLM:\SOFTWARE\Kitware\CMake); run scripts/bootstrap.ps1' }

$ninja = $null
$ncmd = Get-Command ninja -All -ErrorAction SilentlyContinue | Where-Object { $_.Source -notlike "$vs*" } | Select-Object -First 1
if ($ncmd) { $ninja = Split-Path -Parent $ncmd.Source }
if (-not $ninja) {
    $ninja = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Recurse -Filter ninja.exe -ErrorAction SilentlyContinue |
        Select-Object -First 1 -ExpandProperty DirectoryName
}
if (-not $ninja) { throw 'ninja.exe not found (PATH or WinGet packages); run scripts/bootstrap.ps1' }

$env:Path = ((@($cmakeDir, $ninja, $root) | Where-Object { $_ }) + $env:Path) -join ';'
