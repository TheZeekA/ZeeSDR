# SPDX-License-Identifier: GPL-3.0-or-later
# Release check (GPLv3 section 6(a)): the portable zip must CONTAIN the two source zips, byte for byte the standalone ones, plus
# README-SOURCE.txt and the licence files, and the installer script must install them. Exits 1 and lists every gap otherwise.
#   scripts/check-source-bundle.ps1 -PortableZip <zip> -Folder ZeeSDR-<ver>-win-x64 -SourceZip <zip> -DepsZip <zip> [-InstallerScript <iss>]
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$PortableZip,
    # The single folder the portable zip unpacks to (ZeeSDR-<ver>-win-x64).
    [Parameter(Mandatory)][string]$Folder,
    [Parameter(Mandatory)][string]$SourceZip,
    [Parameter(Mandatory)][string]$DepsZip,
    [string]$InstallerScript
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$problems = New-Object System.Collections.Generic.List[string]

# Windows PowerShell 5.1's CreateFromDirectory writes backslash entry names; accept either separator.
function Find-Entry($zip, [string]$name) {
    $zip.Entries | Where-Object { ($_.FullName -replace '\\', '/') -eq $name } | Select-Object -First 1
}

function Get-EntryHash($zip, [string]$name) {
    $e = Find-Entry $zip $name
    if (-not $e) { return $null }
    $s = $e.Open()
    try { return (([BitConverter]::ToString([Security.Cryptography.SHA256]::Create().ComputeHash($s))) -replace '-', '').ToLowerInvariant() }
    finally { $s.Dispose() }
}

$z = [IO.Compression.ZipFile]::OpenRead($PortableZip)
try {
    foreach ($f in $SourceZip, $DepsZip) {
        $leaf = Split-Path -Leaf $f
        $entry = "$Folder/source/$leaf"
        $h = Get-EntryHash $z $entry
        if (-not $h) { $problems.Add("$(Split-Path -Leaf $PortableZip) does not contain $entry"); continue }
        $want = (Get-FileHash -Algorithm SHA256 $f).Hash.ToLowerInvariant()
        if ($h -ne $want) { $problems.Add("$entry in the portable zip differs from the standalone $leaf") }
    }
    foreach ($need in 'source/README-SOURCE.txt', 'SOURCE.txt', 'LICENSE.txt', 'ADDITIONAL-PERMISSIONS.txt', 'THIRD-PARTY-NOTICES.txt') {
        if (-not (Find-Entry $z "$Folder/$need")) { $problems.Add("$(Split-Path -Leaf $PortableZip) does not contain $Folder/$need") }
    }
    $readme = Find-Entry $z "$Folder/source/README-SOURCE.txt"
    if ($readme) {
        $rd = New-Object IO.StreamReader($readme.Open())
        $text = $rd.ReadToEnd(); $rd.Dispose()
        foreach ($n in (Split-Path -Leaf $SourceZip), (Split-Path -Leaf $DepsZip), 'teddyjones@outlook.co.nz', 'ADDITIONAL-PERMISSIONS', 'AlexandreRouma/SDRPlusPlus', 'TheZeekA/ZeeSDR') {
            if (-not $text.Contains($n)) { $problems.Add("README-SOURCE.txt does not mention '$n'") }
        }
        if ($text -notmatch '(?m)^\s+[0-9a-f]{40}\s*$') { $problems.Add('README-SOURCE.txt does not state the full commit') }
    }
}
finally { $z.Dispose() }

if ($InstallerScript) {
    $iss = Get-Content -Raw -Encoding UTF8 $InstallerScript
    $files = [regex]::Escape('Source: "{#AppSourceDir}\source\*"; DestDir: "{app}\source"')
    if ($iss -notmatch "(?m)^$files") { $problems.Add('the installer script has no [Files] entry installing source\* to {app}\source') }
    $icon = [regex]::Escape('"{app}\source"')
    if ($iss -notmatch "(?m)^Name: `"\{autoprograms\}\\[^`"]*[Ss]ource[^`"]*`";\s*Filename: $icon") { $problems.Add('the installer script has no Start-menu shortcut to {app}\source') }
}

if ($problems.Count) { $problems | ForEach-Object { Write-Host "  $_" }; exit 1 }
Write-Host '  source bundle: the portable zip holds both source zips (identical to the standalone ones) and README-SOURCE.txt'
exit 0
