# SPDX-License-Identifier: GPL-3.0-or-later
# Dot-source in each shell: . scripts/devshell.ps1
# Enters the MSVC x64 env, then puts standalone cmake/ninja/vcpkg ahead of the
# copies bundled with Visual Studio (which lack Ninja and are older).
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Visual Studio with VC++ tools not found; run scripts/bootstrap.ps1' }
Import-Module "$vs\Common7\Tools\Microsoft.VisualStudio.DevShell.dll"
Enter-VsDevShell -VsInstallPath $vs -DevCmdArguments '-arch=x64' -SkipAutomaticLocation | Out-Null

$root = [Environment]::GetEnvironmentVariable('VCPKG_ROOT', 'User')
if (-not $root) { $root = 'C:\dev\vcpkg' }
$env:VCPKG_ROOT = $root

$cmake = 'C:\Program Files\CMake\bin'
$ninja = Get-ChildItem "$env:LOCALAPPDATA\Microsoft\WinGet\Packages" -Recurse -Filter ninja.exe -ErrorAction SilentlyContinue |
    Select-Object -First 1 -ExpandProperty DirectoryName
$env:Path = (@($cmake, $ninja, $root) | Where-Object { $_ }) -join ';' + ";$env:Path"
