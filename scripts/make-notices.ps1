# SPDX-License-Identifier: GPL-3.0-or-later
# Writes <Stage>\THIRD-PARTY-NOTICES.txt (UTF-8 with BOM, CRLF) from licenses/third-party.json (plan 5a P17, Task 3):
# ZeeSDR's own notice and the source sentence, then each component with name, version, licence, homepage, source and the
# full licence text. Texts named "vcpkg" come from <VcpkgInstalled>\x64-windows\share\<port>\copyright.
#   scripts/make-notices.ps1 -Stage <app folder> [-VcpkgInstalled <vcpkg_installed dir>] [-Manifest <json>]
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Stage, [string]$VcpkgInstalled, [string]$Manifest)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'notices-lib.ps1')

$m = if ($Manifest) { Read-NoticeManifest $Manifest } else { Read-NoticeManifest }
if (-not (Test-Path $Stage)) { throw "stage folder '$Stage' not found" }
$vi = Resolve-VcpkgInstalled $VcpkgInstalled

function Read-Text([string]$path) {
    $t = [IO.File]::ReadAllText($path, [Text.Encoding]::UTF8)
    return ($t -replace "`r`n", "`n" -replace "`r", "`n").TrimEnd("`n", ' ', "`t")
}

$nl = "`n"
$rule = ('=' * 78)
$sb = New-Object System.Text.StringBuilder
[void]$sb.Append("ZeeSDR - third-party notices$nl$rule$nl$nl")
[void]$sb.Append("ZeeSDR is free software: you can redistribute it and/or modify it under the terms of the GNU General Public$nl")
[void]$sb.Append("License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any$nl")
[void]$sb.Append("later version. ZeeSDR is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY. The licence$nl")
[void]$sb.Append("text is in LICENSE.txt beside this file.$nl$nl")
[void]$sb.Append("ZeeSDR is built on SDR++ by Alexandre Rouma (AlexandreRouma) and its contributors: Copyright (C) Alexandre Rouma and the SDR++$nl"); [void]$sb.Append("contributors, licensed under the GPL, version 3 (the full text follows in the SDR++ entry below). https://github.com/AlexandreRouma/SDRPlusPlus$nl$nl")
[void]$sb.Append("ZeeSDR's own code also carries an additional permission under section 7 of the GPL, about linking with and$nl")
[void]$sb.Append("distributing it alongside the Microsoft WinUI, Windows App SDK and .NET runtime components. It is in$nl")
[void]$sb.Append("ADDITIONAL-PERMISSIONS.txt beside this file.$nl$nl")
[void]$sb.Append("The complete source code of this version of ZeeSDR, and of the third-party libraries built into it, is offered with$nl")
[void]$sb.Append("the installer and the portable zip at no charge (in the source folder); SOURCE.txt beside this file says where it is and how to pass it on.$nl$nl")
[void]$sb.Append("Windows, WinUI, WebView2, .NET and Visual C++ are trademarks of Microsoft Corporation. ZeeSDR is an independent project,$nl")
[void]$sb.Append("not affiliated with or endorsed by Microsoft, and is not signed or certified by it.$nl$nl")
[void]$sb.Append("ZeeSDR also includes the components below. Each is listed with its version, licence, homepage and the place$nl")
[void]$sb.Append("its exact source can be found, followed by its licence text.$nl")

$problems = New-Object System.Collections.Generic.List[string]
foreach ($c in $m.components) {
    [void]$sb.Append("$nl$rule$nl$($c.name)$nl$rule$nl")
    [void]$sb.Append("Version:  $($c.version)$nl")
    [void]$sb.Append("Licence:  $($c.spdx)$nl")
    [void]$sb.Append("Homepage: $($c.homepage)$nl")
    [void]$sb.Append("Source:   $($c.source)$nl")
    $cr = if ($c.PSObject.Properties['copyright']) { $c.copyright } else { $null }
    if ($cr) { [void]$sb.Append("Rights:   $cr$nl") }
    $note = if ($c.PSObject.Properties['note']) { $c.note } else { $null }
    if ($note) { [void]$sb.Append("Note:     $note$nl") }
    foreach ($t in (Get-Field $c 'text')) {
        if ($t -eq 'vcpkg') {
            if (-not $vi) { $problems.Add("no vcpkg_installed tree for '$($c.name)': build the native Release first, or pass -VcpkgInstalled"); continue }
            $p = Join-Path $vi "x64-windows\share\$($c.name)\copyright"
            if (-not (Test-Path $p)) { $problems.Add("copyright file for vcpkg port '$($c.name)' not found at $p"); continue }
        }
        else { $p = Join-Path $script:Repo $t }
        $text = Read-Text $p
        if ($text.Trim().Length -lt 40) { $problems.Add("licence text for '$($c.name)' ($t) is empty"); continue }
        [void]$sb.Append("$nl--- licence text: $(if ($t -eq 'vcpkg') { 'copyright' } else { $t }) ---$nl$nl$text$nl")
    }
}
$out = $sb.ToString()
if ($out -match '(?i)\bTODO\b') { $problems.Add('the notices contain "TODO"') }
if ($problems.Count) { $problems | ForEach-Object { Write-Host $_ }; throw "make-notices: $($problems.Count) problem(s)" }

$dest = Join-Path $Stage 'THIRD-PARTY-NOTICES.txt'
[IO.File]::WriteAllText($dest, ($out -replace "`n", "`r`n"), (New-Object Text.UTF8Encoding($true)))
Write-Host "  wrote THIRD-PARTY-NOTICES.txt ($($m.components.Count) components, $([Math]::Round((Get-Item $dest).Length / 1KB)) KB)"
