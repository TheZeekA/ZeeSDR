# SPDX-License-Identifier: GPL-3.0-or-later
# Regenerates the renderer's reference PNGs (render/tests/golden/*.png, Phase 1b plan P18, R18).
# Runs the golden-labelled tests with ZSR_UPDATE_GOLDENS=1, so expectMatchesGolden writes instead of comparing, then
# shows what changed. Open every new or changed PNG and check it before committing it.
#   scripts/update-render-goldens.ps1 [-Preset all-x64-debug] [-Filter <ctest -R regex>]
# Exit codes: 0 ok; 1 ctest failed or selected no tests; 2 no build directory.
param(
    [string]$Preset = 'all-x64-debug',
    [string]$Filter = '.'
)
$ErrorActionPreference = 'Stop'

$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$buildDir = Join-Path $repo "build\$Preset"
if (-not (Test-Path (Join-Path $buildDir 'CTestTestfile.cmake'))) {
    Write-Error "No configured build in $buildDir; run: cmake --preset $Preset; cmake --build build/$Preset"
    exit 2
}

$previous = $env:ZSR_UPDATE_GOLDENS
$env:ZSR_UPDATE_GOLDENS = '1'
# PowerShell 5.1 turns a native command's stderr (2>&1) into error records; with 'Stop' the first one would end the
# script before the checks below run.
$ErrorActionPreference = 'Continue'
try {
    # All of zsr_gpu_tests is labelled gpu;golden (labels are per executable), so -R does the selecting.
    $output = & ctest --test-dir $buildDir -L golden -R $Filter --output-on-failure 2>&1 | ForEach-Object { "$_" }
    $code = $LASTEXITCODE
} finally {
    $env:ZSR_UPDATE_GOLDENS = $previous
}
$output | ForEach-Object { Write-Host $_ }

if ($output -match 'No tests were found') {
    Write-Host "update-render-goldens: no tests matched -L golden -R '$Filter'; no references were written"
    exit 1
}
if ($code -ne 0) {
    Write-Host "update-render-goldens: ctest failed (exit $code)"
    exit 1
}

Write-Host ''
Write-Host 'Changed references (git status --short render/tests/golden):'
& git -C $repo status --short -- render/tests/golden
exit 0
