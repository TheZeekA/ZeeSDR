# SPDX-License-Identifier: GPL-3.0-or-later
# Release check: the staged app folder (what the installer and the portable zip hold) must carry every runtime resource.
# The expected lists come from the repo and the native build, not a hand-kept list, so a new preset, station list, band plan
# or module that the build produced but the folder lacks fails the build. Lists every gap, exits 1 if any.
#   scripts/check-package-contents.ps1 -Stage <app folder> [-NativeBin build\all-x64-release\bin] [-WithSource]
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Stage,
    [string]$NativeBin,
    # Also require the source\ folder (both source zips and README-SOURCE.txt); package.ps1 passes it unless -NoSourceZip.
    [switch]$WithSource
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$missing = New-Object System.Collections.Generic.List[string]
function Need([string]$rel) { if (-not (Test-Path -LiteralPath (Join-Path $Stage $rel))) { $missing.Add($rel) } }
function NeedAll([string]$srcDir, [string]$filter, [string]$dstDir) {
    if (-not (Test-Path $srcDir)) { return }
    Get-ChildItem $srcDir -Filter $filter -File | ForEach-Object { Need (Join-Path $dstDir $_.Name) }
}

# Resources the app reads beside its exe (AppContext.BaseDirectory): presets, station lists, band plans (ZeeSDR's and SDR++'s),
# the title-bar glyph and icon, the driver helper, the restart helper.
NeedAll (Join-Path $repo 'presets') '*.json' 'presets'
NeedAll (Join-Path $repo 'stationlists') '*.json' 'stationlists'
NeedAll (Join-Path $repo 'bandplans') '*.json' 'bandplans'
NeedAll (Join-Path $repo 'engine\sdrpp\root\res\bandplans') '*.json' 'bandplans'
foreach ($f in 'Assets\zeesdr.ico', 'Assets\zeesdr-glyph-small.svg', 'zeesdr-driver-helper.exe', 'RestartAgent.exe') { Need $f }

# Every module DLL the native build made (the engine loads modules\*.dll), and every top-level native DLL.
if ($NativeBin) {
    NeedAll (Join-Path $NativeBin 'modules') '*.dll' 'modules'
    if (Test-Path $NativeBin) {
        Get-ChildItem $NativeBin -Filter '*.dll' -File | Where-Object { $_.Name -notmatch '^gtest' } | ForEach-Object { Need $_.Name }
    }
}
foreach ($m in 'radio', 'file_source', 'rtl_sdr_source', 'audio_sink', 'scanner', 'recorder', 'rigctl_server', 'pager_decoder', 'vor_receiver', 'meteor_demodulator',
    'network_sink', 'signal_finder', 'iq_exporter', 'sstv_decoder', 'aprs_decoder', 'satellite_predictor') { Need "modules\$m.dll" }

# Licence and notice files, the source offer, and the docs a user reads. Palettes are compiled into zeesdr_render.dll
# (render/cmake/embed_palettes.cmake) and the engine's res\ folder (colormaps, fonts, icons, themes) is never read by
# ZeeSDR (it only reads the band plans, copied above), so neither is a folder here.
foreach ($f in 'LICENSE.txt', 'ADDITIONAL-PERMISSIONS.txt', 'THIRD-PARTY-NOTICES.txt', 'SOURCE.txt', 'README.txt', 'INSTALL.txt') { Need $f }
if ($WithSource) {
    Need 'source\README-SOURCE.txt'
    $zips = @(Get-ChildItem (Join-Path $Stage 'source') -Filter '*.zip' -File -ErrorAction SilentlyContinue)
    if ($zips.Count -lt 2) { $missing.Add('source\*.zip (the source zip and the third-party source zip)') }
}

if ($missing.Count) {
    Write-Host "check-package-contents: the app folder lacks $($missing.Count) required item(s):" -ForegroundColor Red
    $missing | ForEach-Object { Write-Host "  $_" -ForegroundColor Red }
    exit 1
}
Write-Host "check-package-contents: OK ($Stage)" -ForegroundColor Green
