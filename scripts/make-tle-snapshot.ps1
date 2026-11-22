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
# A record line must be 69 characters of the TLE character set with a correct modulo-10 checksum.
function Test-TleLine([string]$line) {
    if ($line.Length -ne 69 -or $line -notmatch '^[0-9A-Za-z .+-]{69}$') { return $false }
    $sum = 0
    foreach ($c in $line.Substring(0, 68).ToCharArray()) { if ($c -ge '0' -and $c -le '9') { $sum += [int]$c - 48 } elseif ($c -eq '-') { $sum++ } }
    return $line[68] -ge '0' -and $line[68] -le '9' -and ($sum % 10) -eq ([int]$line[68] - 48)
}$seen = @{}
$out = New-Object System.Text.StringBuilder
[void]$out.Append("# snapshot $((Get-Date).ToUniversalTime().ToString('yyyy-MM-dd')) source celestrak.org`n")
foreach ($group in 'STATIONS', 'AMATEUR', 'WEATHER') {
    $r = Invoke-WebRequest -Uri "https://celestrak.org/NORAD/elements/gp.php?GROUP=$group&FORMAT=TLE" -UserAgent 'ZeeSDR' -MaximumRedirection 0 -TimeoutSec 20 -UseBasicParsing
    if ($r.StatusCode -ne 200) { throw "celestrak.org answered $($r.StatusCode) for $group; stopping." }
    $lines = @($r.Content -split "`r?`n" | Where-Object { $_ -ne '' })
    # Resync on malformed blocks: look for a line 1 directly followed by a line 2, whatever came before.
    for ($i = 0; $i + 1 -lt $lines.Count; $i++) {
        if (-not ($lines[$i].StartsWith('1 ') -and $lines[$i + 1].StartsWith('2 '))) { continue }
        $l1 = $lines[$i].TrimEnd(); $l2 = $lines[$i + 1].TrimEnd()
        $name = if ($i -gt 0 -and -not ($lines[$i - 1].StartsWith('1 ') -or $lines[$i - 1].StartsWith('2 '))) { $lines[$i - 1].Trim() } else { '' }
        if (-not (Test-TleLine $l1) -or -not (Test-TleLine $l2) -or $l1.Substring(2, 5) -ne $l2.Substring(2, 5)) { continue }
        $n = [int]$l1.Substring(2, 5)
        if ($name.Length -eq 0 -or $name.Length -gt 24) { $name = "SAT $n" }
        if ($wanted -contains $n -and -not $seen.ContainsKey($n)) {
            $seen[$n] = $true
            [void]$out.Append($name + "`n" + $l1 + "`n" + $l2 + "`n")
        }
        $i++
    }    Start-Sleep -Seconds 5
}
$missing = $wanted | Where-Object { -not $seen.ContainsKey($_) }
if ($missing) { Write-Warning "Not found on celestrak.org: $($missing -join ', ')" }
[IO.File]::WriteAllText((Join-Path $repo 'satellites\tle-snapshot.txt'), $out.ToString(), (New-Object Text.UTF8Encoding $false))
Write-Host "Wrote $($seen.Count) satellites."
