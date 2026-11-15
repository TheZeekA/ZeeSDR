# SPDX-License-Identifier: GPL-3.0-or-later
# Baseline-only: fetch PothosSDR (provides volk + librtlsdr for the unmodified upstream build).
$ErrorActionPreference = 'Stop'
$url  = 'https://downloads.myriadrf.org/builds/PothosSDR/PothosSDR-2021.07.25-vc16-x64.exe'
$sha  = '705D962F578A9595A31D00E71AC68EB5CA951F3D3CB6091BF99BD13368960DA9'
$root = Split-Path -Parent $PSScriptRoot
$dl   = Join-Path $root 'build/third_party_dl'
$exe  = Join-Path $dl 'pothos.exe'
$out  = Join-Path $dl 'pothos'
$sevenZip = 'C:\Program Files\7-Zip\7z.exe'
if (-not (Test-Path $sevenZip)) { throw '7-Zip not found at C:\Program Files\7-Zip\7z.exe' }
New-Item -ItemType Directory -Force $dl | Out-Null

function Test-Hash { (Test-Path $exe) -and ((Get-FileHash $exe -Algorithm SHA256).Hash -eq $sha) }
if (-not (Test-Hash)) {
    curl.exe -L -f -o $exe $url
    if ($LASTEXITCODE -ne 0) { throw "download failed: $url" }
    $got = (Get-FileHash $exe -Algorithm SHA256).Hash
    if ($got -ne $sha) { Remove-Item $exe -Force; throw "SHA-256 mismatch: expected $sha, got $got" }
}
Write-Host "installer SHA-256 verified"

$required = 'lib/volk.lib','bin/volk.dll','lib/rtlsdr.lib','bin/rtlsdr.dll','include'
function Test-Layout { ($required | Where-Object { -not (Test-Path (Join-Path $out $_)) }).Count -eq 0 }
if (-not (Test-Layout)) {
    & $sevenZip x $exe "-o$out" -y -bso0 -bsp0
    if ($LASTEXITCODE -ne 0) { throw '7z extraction failed' }
}
foreach ($r in $required) { if (-not (Test-Path (Join-Path $out $r))) { throw "missing after extract: $r" } }
Write-Host "PothosSDR ready at $out"
