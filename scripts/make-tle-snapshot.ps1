# SPDX-License-Identifier: GPL-3.0-or-later
# Maintainer-run, by hand, at release time: refreshes satellites\tle-snapshot.txt from celestrak.org.
# This is the ONLY script that uses the network for satellite data. Tests and CI never run it, and users never need to.
# It makes three requests (STATIONS, AMATEUR, WEATHER), a few seconds apart, and keeps only the catalog's satellites.
#   scripts/make-tle-snapshot.ps1
[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$catalog = Get-Content (Join-Path $repo 'satellites\satellites.json') -Raw | ConvertFrom-Json
$wanted = @($catalog | Where-Object { -not $_.retired } | ForEach-Object { [int]$_.norad })
$seen = @{}
$out = New-Object System.Text.StringBuilder
[void]$out.Append("# snapshot $((Get-Date).ToUniversalTime().ToString('yyyy-MM-dd')) source celestrak.org`n")
foreach ($group in 'STATIONS', 'AMATEUR', 'WEATHER') {
    $r = Invoke-WebRequest -Uri "https://celestrak.org/NORAD/elements/gp.php?GROUP=$group&FORMAT=TLE" -UserAgent 'ZeeSDR' -MaximumRedirection 0 -TimeoutSec 20 -UseBasicParsing
    if ($r.StatusCode -ne 200) { throw "celestrak.org answered $($r.StatusCode) for $group; stopping." }
    $lines = @($r.Content -split "`r?`n" | Where-Object { $_ -ne '' })
    for ($i = 0; $i + 2 -lt $lines.Count; $i += 3) {
        $n = [int]$lines[$i + 1].Substring(2, 5)
        if ($wanted -contains $n -and -not $seen.ContainsKey($n)) {
            $seen[$n] = $true
            [void]$out.Append($lines[$i].Trim() + "`n" + $lines[$i + 1].TrimEnd() + "`n" + $lines[$i + 2].TrimEnd() + "`n")
        }
    }
    Start-Sleep -Seconds 5
}
$missing = $wanted | Where-Object { -not $seen.ContainsKey($_) }
if ($missing) { Write-Warning "Not found on celestrak.org: $($missing -join ', ')" }
[IO.File]::WriteAllText((Join-Path $repo 'satellites\tle-snapshot.txt'), $out.ToString(), (New-Object Text.UTF8Encoding $false))
Write-Host "Wrote $($seen.Count) satellites."
