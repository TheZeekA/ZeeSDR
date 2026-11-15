# THROWAWAY spike (Task 14). Builds spike_render.dll (CMake/MSVC) and SpikeApp (dotnet, unpackaged WinUI 3).
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
. (Join-Path $here '..\..\scripts\devshell.ps1')
cmake -S "$here\spike_render" -B "$here\spike_render\build" -G 'Visual Studio 17 2022' -A x64
if ($LASTEXITCODE) { throw 'cmake configure failed' }
cmake --build "$here\spike_render\build" --config Release
if ($LASTEXITCODE) { throw 'spike_render build failed' }
dotnet build "$here\SpikeApp\SpikeApp.csproj" -c Release
if ($LASTEXITCODE) { throw 'SpikeApp build failed' }
Write-Host "OK: $here\SpikeApp\bin\x64\Release\net10.0-windows10.0.26100.0\win-x64\SpikeApp.exe"
