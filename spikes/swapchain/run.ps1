# THROWAWAY spike (Task 14). Launches the spike. -Measure runs the automated checks, writes
# findings/metrics.json + PNGs and exits (keep the window unobstructed and the mouse off it).
param([switch]$Measure)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$exe = "$here\SpikeApp\bin\x64\Release\net10.0-windows10.0.26100.0\win-x64\SpikeApp.exe"
if (-not (Test-Path $exe)) { throw "not built; run $here\build.ps1" }
$findings = "$here\findings"
if ($Measure) {
    $p = Start-Process $exe -ArgumentList '--measure', '--out', "`"$findings`"" -WorkingDirectory (Split-Path $exe) -PassThru
    if (-not $p.WaitForExit(240000)) { $p.Kill(); throw 'measure timed out' }
    Write-Host "exit $($p.ExitCode); results in $findings\metrics.json"
} else {
    Start-Process $exe -WorkingDirectory (Split-Path $exe)
}
